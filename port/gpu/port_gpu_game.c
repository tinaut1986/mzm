/*
 * What the GPU renderer asks of the game itself (docs/gpu-renderer-common.md): where the
 * camera is, which cutscene page is on screen, the room's item tanks and door footprints, the
 * door tunnel, how each BG scrolls in the WIDE view and whether Samus's close-up is showing.
 * Reads the game's own state (it includes the game headers, which port_gpu_collect.c cannot
 * next to a platform's graphics headers); draws nothing. Moved from the 3DS's
 * port_ppu_mzm.c, whose PortPpuMzm_ names these functions keep.
 */
#include "port_wide_view.h" /* PORT_DOOR_TUNNEL_* */

#include "gba/memory.h"
#include "macros.h"
#include "port_gba_mem.h"
#include "scroll.h" /* ScrollGetBg3Scroll, for PortPpuMzm_WideLayerDivisor */
#include "constants/block.h"
#include "constants/clipdata.h"
#include "constants/color_fading.h"
#include "constants/cutscene.h"         /* CUTSCENE_DATA */
#include "constants/game_state.h"
#include "constants/in_game_cutscene.h" /* IGC_CLOSE_UP */
#include "constants/room.h"
#include "data/shortcut_pointers.h"     /* sNonGameplayRamPointer */
#include "structs/bg_clip.h"
#include "structs/clipdata.h"
#include "structs/color_effects.h"      /* gColorFading, for PortPpuMzm_DoorTunnel */
#include "structs/connection.h"
#include "structs/cutscene.h"
#include "structs/game_state.h"
#include "structs/in_game_cutscene.h"   /* gInGameCutscene */
#include "structs/room.h"
#include "structs/scroll.h"
#include "structs/tourian_escape.h"     /* TOURIAN_ESCAPE_DATA */

#include <stdbool.h>
#include <stdint.h>

/* Populated by RoomInitDoors (src/room.c), as in port_debug_cheats.c's debug warp. */
extern const struct Door* sAreaDoorsPointers[AREA_ENTRY_COUNT];

/* Cap for the door-table walk: the table ends in a DOOR_TYPE_NONE entry, not a count, and
 * the biggest real one (Chozodia) has 246 doors. Same cap as port_debug_cheats.c's warp. */
#define PORT_WARP_MAX_DOORS 512

/* ---------------------------------------------------------------------
 * World pixel shown at screen (0,0).
 *
 * This used to back PortPpuMzm_ClipIsSolidAtScreen, a per-tile clipdata
 * probe the stereo renderer asked for depth. That approach is gone --
 * clipdata is a collision grid, not an outline of what is drawn, and using
 * it per tile tore ramps and rock ledges apart every 16px (see
 * EffectiveBgPriority in port_gpu_renderer.c for the full history). Depth
 * now comes from BG priority reconciled against the sprite priorities on
 * screen, and needs no clipdata at all.
 *
 * Two consumers remain. The scene recorder's clip grid, which is still
 * worth capturing: clipdata and the camera live in EWRAM, so without it no
 * recording can say where in the world a frame actually was, which is what
 * made the ramp diagnosis possible in the first place. And the GPU
 * renderer's per-block layer corrections (port_layer_fixes.c), which are
 * keyed to absolute room-block positions and so need the world position of
 * screen (0,0) to turn an on-screen tile back into a room block.
 *
 * The world position of screen pixel 0 comes from the BG SCROLL REGISTERS,
 * not from the camera. The two agree only while the camera is still:
 * decoding a ledge-grab recording (191 samples carrying both) showed
 * camPixelX - BG1HOFS == 0 always, but camPixelY - BG1VOFS drifting to as
 * much as -37 whenever the camera moved vertically -- over two 16px clip
 * blocks. The registers are 9 bits, so they only give position modulo 512;
 * the camera resolves WHICH 512px window we are in, exact as long as the
 * two never disagree by more than 256px, orders of magnitude beyond the
 * observed drift. BG1 is the layer clipdata belongs to, so its registers
 * are the ones that define the grid's alignment.
 * ------------------------------------------------------------------- */
void PortPpuMzm_ScreenOrigin(int* outX, int* outY) {
    const int kScrollMask = 0x1FF;
    int bg1Hofs = (int)(gIoMem[0x14] | (gIoMem[0x15] << 8)) & kScrollMask;
    int bg1Vofs = (int)(gIoMem[0x16] | (gIoMem[0x17] << 8)) & kScrollMask;
    int camPixelX = (int)gCamera.xPosition / SUB_PIXEL_RATIO;
    int camPixelY = (int)gCamera.yPosition / SUB_PIXEL_RATIO;
    *outX = camPixelX + ((((bg1Hofs - camPixelX) & kScrollMask) + 256) & kScrollMask) - 256;
    *outY = camPixelY + ((((bg1Vofs - camPixelY) & kScrollMask) + 256) & kScrollMask) - 256;
}

/* Which page of a montage cutscene is on screen. A single GM_CUTSCENE or
 * GM_TOURIAN_ESCAPE runs many pages back to back, and several of them use
 * the SAME layer config (e.g. the Tourian escape's flight pages are all
 * "BG0 + OBJ, priority 0"), so the DISPCNT/BGCNT layout signature cannot
 * tell them apart -- an override keyed to the layout alone hits every page.
 * The per-mode state machine's stage index does distinguish them. */
int PortPpuMzm_CutsceneStage(void) {
    if (sNonGameplayRamPointer == NULL) return 0;
    switch (gMainGameMode) {
        case GM_TOURIAN_ESCAPE: return (int)TOURIAN_ESCAPE_DATA.stage;
        case GM_CUTSCENE:       return (int)CUTSCENE_DATA.timeInfo.stage;
        default:                return 0;
    }
}

/* ---------------------------------------------------------------------
 * Visible item-tank blocks in the current room.
 *
 * The in-world Energy / Missile / Super Missile / Power Bomb tank icon is an
 * ANIMATED tile: its pixels are streamed at runtime from sAnimatedTankGfx
 * (data/animated_tiles_data.c), not stored in any BG block map. So the tank
 * is invisible to tools/layer-workbench (which renders BG0..2 statically from
 * the tileset) and cannot be moved with a port_layer_fixes.inc entry. Yet as
 * a BG1 tile it inherits the BG play-plane depth tier (nearer to the viewer
 * than the world-sprite plane), which reads as the tank floating in front of
 * Samus instead of sitting with her.
 *
 * This is NOT the abandoned per-tile clipdata depth probe (see
 * PortPpuMzm_ScreenOrigin's history): that inferred a layer from raw
 * solidity and tore ramps apart every 16px. Here we scan the room's clip
 * behaviours, keep only the exact blocks whose behaviour is a visible tank
 * (0x38..0x3F), and the renderer lifts only those blocks. Same "keyed to an
 * absolute room-block position, human-scoped" model as port_layer_fixes,
 * just derived from the data instead of hand-authored.
 *
 * Rescanned every frame, not once per room: a HIDDEN tank (0x34..0x37) looks
 * like wall and is excluded, but shooting it rewrites its clipdata to the
 * visible behaviour mid-room (BlockProcess -> BLOCK_LIFE_TYPE_TANK,
 * src/block.c). A once-per-room scan missed that and left the freshly
 * revealed tank at the wall's depth plane. A full block-grid walk is a few
 * thousand u16 reads -- noise next to the frame it feeds.
 * ------------------------------------------------------------------- */
#define PORT_TANK_MAX 24

static uint16_t sTankBlockX[PORT_TANK_MAX];
static uint16_t sTankBlockY[PORT_TANK_MAX];
static int sTankCount = 0;

void PortPpuMzm_ScanRoomTanks(void) {
    sTankCount = 0;

    const uint16_t* decomp = gBgPointersAndDimensions.pClipDecomp;
    const uint16_t* behaviours = gTilemapAndClipPointers.pClipBehaviors;
    const int w = (int)gBgPointersAndDimensions.clipdataWidth;
    const int h = (int)gBgPointersAndDimensions.clipdataHeight;
    if (decomp == NULL || behaviours == NULL || w <= 0 || h <= 0)
        return;

    for (int by = 0; by < h; ++by) {
        for (int bx = 0; bx < w; ++bx) {
            uint16_t b = behaviours[decomp[by * w + bx]];
            if (b >= CLIP_BEHAVIOR_ENERGY_TANK &&
                b <= CLIP_BEHAVIOR_UNDERWATER_POWER_BOMB_TANK) {
                if (sTankCount < PORT_TANK_MAX) {
                    sTankBlockX[sTankCount] = (uint16_t)bx;
                    sTankBlockY[sTankCount] = (uint16_t)by;
                    ++sTankCount;
                }
            }
        }
    }
}

int PortPpuMzm_RoomTankCount(void) {
    return sTankCount;
}

void PortPpuMzm_RoomTankBlock(int i, int* blockX, int* blockY) {
    *blockX = (int)sTankBlockX[i];
    *blockY = (int)sTankBlockY[i];
}

bool PortPpuMzm_IsVisibleTankBlock(int blockX, int blockY) {
    for (int i = 0; i < sTankCount; ++i) {
        if (sTankBlockX[i] == (uint16_t)blockX && sTankBlockY[i] == (uint16_t)blockY)
            return true;
    }
    return false;
}

/* ------------------------------------------------------------------
 * Door footprint depth unification
 *
 * A doorway reads as one object -- the recessed tunnel on BG1 plus the
 * lintel/sill ledge that MZM paints on BG2 right above and below it.
 * BG1 lands on the play plane, BG2 a plane back, so in stereo the ledge
 * detaches from the frame and Samus wedges into the gap.
 *
 * The renderer pulls the DEPTH of the opaque BG0/BG1/BG2 tiles in this
 * footprint onto the play plane (BG3, the parallax backdrop, is never
 * touched). The footprint per door is a tight rectangle, NO horizontal
 * growth:
 *
 *   - the door's own column span (xStart..xEnd) from sAreaDoorsPointers,
 *     widened one block each side -- the outboard one is wall (BG1,
 *     already on the play plane, a no-op), the inboard one is the trim
 *     next to the hatch,
 *   - ONLY the PORT_DOOR_DEPTH_MARGIN_Y rows above yStart and below yEnd,
 *     the lintel/sill ledge. The door's own rows (yStart..yEnd) are the
 *     animated hatch capsule and are left on their own plane -- pulling
 *     them forward made the backdrop revealed as the capsule opens draw on
 *     top of the scene.
 *
 * An earlier version grew each row along the BG2 run to avoid cutting a
 * ledge mid-run. It reached too far and dragged actual background forward,
 * so it is gone: only the blocks immediately around the opening move.
 *
 * Rebuilt on room change; the on-screen test and per-tile lookup run per
 * frame. Stored as per-row spans (all rows the same x range here) so the
 * lookup and the seam-free bbox share one path.
 * ------------------------------------------------------------------ */
#define PORT_DOOR_DEPTH_SPANS 96
#define PORT_DOOR_DEPTH_MARGIN_Y 2   /* rows added above and below */

static uint16_t sDoorSpanY[PORT_DOOR_DEPTH_SPANS];
static uint16_t sDoorSpanX0[PORT_DOOR_DEPTH_SPANS];
static uint16_t sDoorSpanX1[PORT_DOOR_DEPTH_SPANS];
static int sDoorSpanCount = 0;

void PortPpuMzm_SetDoorDepthRoom(int area, int room) {
    sDoorSpanCount = 0;
    if (area < 0 || area >= AREA_ENTRY_COUNT) return;
    const struct Door* doors = sAreaDoorsPointers[area];
    if (doors == NULL) return;

    const int bw = (int)gBgPointersAndDimensions.backgrounds[1].width;

    /* Clipdata, for telling a real hatch door from a plain screen edge.
     * The Door table also holds vertical "fall through the floor / climb
     * through the ceiling" transitions and area seams; their rect is a wide
     * strip along a room edge, and pulling all of that forward looked wrong
     * (a free-fall transition floated the whole floor band). A genuine door
     * has CLIP_BEHAVIOR_DOOR_TRANSITION somewhere in its rect; the edge
     * transitions have CLIP_BEHAVIOR_VERTICAL_* or nothing. */
    const uint16_t* clip = gBgPointersAndDimensions.pClipDecomp;
    const uint16_t* clipBeh = gTilemapAndClipPointers.pClipBehaviors;
    const int cw = (int)gBgPointersAndDimensions.clipdataWidth;
    const int ch = (int)gBgPointersAndDimensions.clipdataHeight;

    for (int i = 0; i < PORT_WARP_MAX_DOORS; ++i) {
        const struct Door* d = &doors[i];
        if (d->type == DOOR_TYPE_NONE) break;          /* table terminator */
        if (d->sourceRoom != (u8)room) continue;

        /* Require a DOOR_TRANSITION block inside the door's own rect. */
        if (clip != NULL && clipBeh != NULL && cw > 0 && ch > 0) {
            bool isHatchDoor = false;
            for (int cy = (int)d->yStart; cy <= (int)d->yEnd && !isHatchDoor; ++cy) {
                if (cy < 0 || cy >= ch) continue;
                for (int cx = (int)d->xStart; cx <= (int)d->xEnd; ++cx) {
                    if (cx < 0 || cx >= cw) continue;
                    if (clipBeh[clip[cy * cw + cx]] == CLIP_BEHAVIOR_DOOR_TRANSITION) {
                        isHatchDoor = true;
                        break;
                    }
                }
            }
            if (!isHatchDoor) continue;
        }

        int dx0 = (int)d->xStart - 1, dx1 = (int)d->xEnd + 1;
        /* A door against the room's edge: the trim runs on to the edge, and
         * the block or two past the outboard one would otherwise stay on
         * their own plane -- a lone tile at the end of the lintel/sill that
         * sits at a different depth from the rest. Take them too. */
        if (dx0 <= 2) dx0 = 0;
        if (bw > 0 && dx1 >= bw - 3) dx1 = bw - 1;
        int y0 = (int)d->yStart - PORT_DOOR_DEPTH_MARGIN_Y;
        int y1 = (int)d->yEnd   + PORT_DOOR_DEPTH_MARGIN_Y;
        if (y0 < 0) y0 = 0;

        for (int y = y0; y <= y1; ++y) {
            /* Only the lintel/sill trim -- the MARGIN_Y rows above yStart and
             * below yEnd. The door's own rows (yStart..yEnd) are the animated
             * hatch capsule; pulling those forward makes the background
             * revealed as the capsule opens draw ON TOP of the scene even
             * though it is drawn behind. The capsule's presence is still what
             * puts the trim rows in the footprint -- but the capsule tiles
             * themselves stay on their own plane. */
            if (y >= (int)d->yStart && y <= (int)d->yEnd) continue;
            if (sDoorSpanCount >= PORT_DOOR_DEPTH_SPANS) return;
            sDoorSpanY[sDoorSpanCount]  = (uint16_t)y;
            sDoorSpanX0[sDoorSpanCount] = (uint16_t)dx0;
            sDoorSpanX1[sDoorSpanCount] = (uint16_t)dx1;
            ++sDoorSpanCount;
        }
    }
}

int PortPpuMzm_DoorDepthCount(void) { return sDoorSpanCount; }

/* Span i of the door footprint: block row y, block columns x0..x1. */
void PortPpuMzm_DoorDepthSpan(int i, int* y, int* x0, int* x1) {
    *y = (int)sDoorSpanY[i];
    *x0 = (int)sDoorSpanX0[i];
    *x1 = (int)sDoorSpanX1[i];
}

/* Any door span overlapping the block-space box [bx0,bx1] x [by0,by1]. */
bool PortPpuMzm_DoorDepthInView(int bx0, int by0, int bx1, int by1) {
    for (int i = 0; i < sDoorSpanCount; ++i) {
        int y = (int)sDoorSpanY[i];
        if (y >= by0 && y <= by1 &&
            (int)sDoorSpanX0[i] <= bx1 && (int)sDoorSpanX1[i] >= bx0)
            return true;
    }
    return false;
}

bool PortPpuMzm_IsDoorDepthBlock(int blockX, int blockY) {
    for (int i = 0; i < sDoorSpanCount; ++i) {
        if ((int)sDoorSpanY[i] == blockY &&
            blockX >= (int)sDoorSpanX0[i] && blockX <= (int)sDoorSpanX1[i])
            return true;
    }
    return false;
}

/* ---------------------------------------------------------------------
 * The door tunnel of a door transition (COLOR_FADING_DOOR_TRANSITION and its
 * white variant). BG3 holds the tunnel graphic from
 * ColorFadingProcess_DoorTransition stage 3 -- still over the room being
 * left -- until ColorFadingUpdate_DoorTransition has slid it to the new
 * room's door and put the room's BG3 back (its stage 3 ends by jumping to
 * stage 5). The slide is gBackgroundPositions.doorTransition moving toward
 * gDoorPositionStart: vertically first (stage 1), then horizontally
 * (stage 3). Positions are BG3 scroll, in pixels.
 * ------------------------------------------------------------------- */
int PortPpuMzm_DoorTunnel(int* outX, int* outY, int* outTargetX, int* outTargetY, int* outPause) {
    if (gMainGameMode != GM_INGAME && gMainGameMode != GM_DEMO) return PORT_DOOR_TUNNEL_NONE;
    if (gColorFading.type != COLOR_FADING_DOOR_TRANSITION && gColorFading.type != COLOR_FADING_WHITE)
        return PORT_DOOR_TUNNEL_NONE;
    int phase = PORT_DOOR_TUNNEL_NONE;
    if (gSubGameMode1 == SUB_GAME_MODE_LOADING_ROOM && gColorFading.stage >= 3)
        phase = PORT_DOOR_TUNNEL_OLD_ROOM;
    else if (gSubGameMode1 == 0)
        /* One frame between leaving the old room and the slide (InitAndLoadGenerics): the
         * tunnel is still what BG3 shows. Without it that frame drew BG3 as the room's, every
         * repeat of the tunnel's map at once. */
        phase = PORT_DOOR_TUNNEL_OLD_ROOM;
    else if (gSubGameMode1 == SUB_GAME_MODE_DOOR_TRANSITION && gColorFading.stage <= 3)
        phase = PORT_DOOR_TUNNEL_SLIDING;
    if (outX) *outX = gBackgroundPositions.doorTransition.x;
    if (outY) *outY = gBackgroundPositions.doorTransition.y;
    if (outTargetX) *outTargetX = gDoorPositionStart.x;
    if (outTargetY) *outTargetY = gDoorPositionStart.y;
    if (outPause) {
        /* ColorFadingUpdate_DoorTransition: stage 2 waits while unk_3 counts
         * 1, 2, 3, then stage 3 slides horizontally. */
        *outPause = gColorFading.stage < 2 ? 0
                  : gColorFading.stage == 2 ? (gColorFading.unk_3 > PORT_DOOR_TUNNEL_PAUSE_FRAMES
                                                   ? PORT_DOOR_TUNNEL_PAUSE_FRAMES : gColorFading.unk_3)
                  : PORT_DOOR_TUNNEL_PAUSE_FRAMES;
    }
    return phase;
}

/* ---------------------------------------------------------------------
 * WIDE view: how each BG scrolls against the camera.
 *
 * The WIDE view slides past the GBA camera near a scroll limit (see
 * ComputeWideView in port_gpu_renderer.c). Sliding every layer by the same
 * amount is only right for the layers that follow the camera 1:1; a parallax
 * backdrop that moves at half the camera's speed has to slide half as far, or
 * it keeps drifting while the scenery in front is held still. These are the
 * game's own rules (ScrollBg3, ScrollBg2, ScrollUpdateEffectAndHazePosition
 * in src/scroll.c), reduced to "layer moves 1/divisor as far as the camera".
 * 0 means the layer does not follow the camera at all.
 * ------------------------------------------------------------------- */
int PortPpuMzm_WideLayerDivisor(int bg, int vertical) {
    /* The door tunnel is drawn on BG3 in screen space, over the door: it
     * slides with the view like the room itself, whatever the room's own
     * BG3 does. */
    if (bg == 3 && PortPpuMzm_DoorTunnel(NULL, NULL, NULL, NULL, NULL) != PORT_DOOR_TUNNEL_NONE) return 1;
    switch (bg) {
        case 0:
            if (gCurrentRoomEntry.bg0Prop & BG_PROP_RLE_COMPRESSED)
                return (gCurrentRoomEntry.bg0Prop == 0x11 && !vertical) ? 2 : 1;
            if (gCurrentRoomEntry.effectY == USHORT_MAX && gCurrentRoomEntry.bg0Prop == BG_PROP_CLOSE_UP)
                return 0;
            return 1;
        case 1:
            return 1;
        case 2:
            return (gCurrentRoomEntry.bg2Prop & BG_PROP_RLE_COMPRESSED) ? 1 : 0;
        case 3: {
            const u32 types = ScrollGetBg3Scroll();
            const u32 type = vertical ? HIGH_SHORT(types) : LOW_BYTE(types);
            if (type == BG3_SCROLLING_TYPE_NORMAL) return 1;
            if (type == BG3_SCROLLING_TYPE_HALVED)
                /* Counted from the room's bottom, "halved" is really a quarter. */
                return (vertical && gCurrentRoomEntry.bg3FromBottomFlag) ? 4 : 2;
            if (type == BG3_SCROLLING_TYPE_QUARTERED) return 4;
            return 0;
        }
        default:
            return 1;
    }
}

/* Whether the room's BG tiles at VRAM 0x9000-0xAFFF are in EWRAM 0x1E000 instead of VRAM: from the
 * room load that queues the close-up (InGameCutsceneCheckPlayOnTransition saves them there and
 * decompresses its own graphics over them; InGameCutsceneCheckStartQueued gives it its number in
 * the same load) until its stage 12 copies them back. BG1 and BG2 use them, and in the GBA frame
 * the close-up hides them, but the WIDE view's margins show them. Not the room's bg0Prop:
 * BG_PROP_CLOSE_UP is also what any room with an LZ77 BG0 has (it is LZ77 | 1), demos and the
 * title included. */
int PortPpuMzm_CloseUpRoomTilesSaved(void) {
    extern int16_t gMainGameMode;
    return gMainGameMode == 4 /* GM_INGAME */ &&
           (gInGameCutscene.cutsceneNumber & IGC_NO_STARTED_FLAG) == IGC_CLOSE_UP && gInGameCutscene.stage <= 12;
}

/* Whether Samus's close-up (the in-game cutscene when she lands, issue #35) is on screen: from the
 * stage that loads its picture through stage 12, which puts the room's graphics back
 * (InGameCutsceneSamusCloseUp); until then the room's layers hold junk past the GBA frame. Not
 * the room's bg0Prop: the cutscene leaves it at BG_PROP_CLOSE_UP for as long as Samus stays in
 * that room. */
int PortPpuMzm_WideCloseUpActive(void) {
    /* A running cutscene's number carries IGC_STARTED_FLAG. */
    return (gInGameCutscene.cutsceneNumber & IGC_NO_STARTED_FLAG) == IGC_CLOSE_UP && gInGameCutscene.stage >= 1 &&
           gInGameCutscene.stage <= 12;
}
