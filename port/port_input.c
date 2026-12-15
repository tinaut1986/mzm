/* The remappable buttons, shared by the 3DS and the PS Vita: each console reads its buttons into
 * the ten slots of port_input.h, and PortInput_ApplyMapping turns them into GBA keys through the
 * player's mapping (OPTIONS > CONTROLS, Port_Config_GetButtonMapping) and the assists: rapid fire,
 * quick morph, the automatic bomb and space jumps (port_auto_bomb.c, port_auto_space_jump.c). The
 * mapping itself is kept by each console; this file only applies it. Moved here from
 * platform/3ds/source/platform_3ds_minimal.c and port_ppu_mzm.c. */

#include "port_input.h"

#include <stdbool.h>
#include <stdint.h>

#include "port_auto_bomb.h"
#include "port_auto_space_jump.h"

#include "constants/game_state.h"
#include "constants/samus.h"
#include "structs/game_state.h"
#include "structs/samus.h"
#include "types.h"

extern int Port_Config_GetButtonMapping(int buttonIndex);
extern bool Port_RA_IsHardcore(void);

/* What each slot sends the game as it is, outside the mapping: the GBA button of the same name
 * (X, Y, ZL and ZR have none). */
static const uint16_t kPlainKeys[PORT_INPUT_SLOTS] = {
    1u << 0, /* A */
    1u << 1, /* B */
    0, 0,    /* X, Y */
    1u << 9, /* L */
    1u << 8, /* R */
    0, 0,    /* ZL, ZR */
    1u << 3, /* START */
    1u << 2, /* SELECT */
};

/* Quick Morph (below) needs to know Samus's current pose
 * "class" to decide which key to simulate and when it's done:
 *  - entering ball form takes KEY_DOWN TWICE (standing -> crouching on the
 *    first gChangedInput edge, crouching -> morphing on the second -- see
 *    samus.c's SamusCrouching), so the caller must keep sending DOWN edges
 *    until the class becomes MORPHED;
 *  - leaving it takes KEY_UP once to start unmorphing (SamusMorphball's
 *    "Check unmorphing" block), but that only lands Samus in CROUCHING
 *    (SamusUnmorphingGfx hard-sets SPOSE_CROUCHING once the animation ends)
 *    -- a second UP edge is needed from there to actually stand up
 *    (SamusCrouching's own KEY_UP check), so the caller must keep sending UP
 *    edges until the class becomes NORMAL, not just until it leaves MORPHED.
 * A previous version only checked "is Samus in the ball family" and fired a
 * single fixed-length KEY_DOWN pulse, which produces just one edge -- Samus
 * would crouch and get stuck, i.e. behave like a plain Down button. */
int Port_Samus_GetPoseClass(void) {
    switch (gSamusData.pose) {
        case SPOSE_MORPHING:
        case SPOSE_MORPH_BALL:
        case SPOSE_ROLLING:
        case SPOSE_UNMORPHING:
        case SPOSE_MORPH_BALL_MIDAIR:
        case SPOSE_MORPH_BALL_ON_ZIPLINE:
        case SPOSE_PULLING_YOURSELF_INTO_A_MORPH_BALL_TUNNEL:
        case SPOSE_GETTING_HURT_IN_MORPH_BALL:
        case SPOSE_GETTING_KNOCKED_BACK_IN_MORPH_BALL:
            return 2; /* morphed (or mid-transition into/out of ball form) */
        case SPOSE_CROUCHING:
        case SPOSE_UNCROUCHING_FROM_CRAWLING:
        case SPOSE_UNCROUCHING_SUITLESS:
            return 1; /* crouching (or standing back up from it) */
        default:
            return 0; /* normal (standing, walking, jumping, shooting, ...) */
    }
}

/* Whether Samus can actually become a morph ball right now. The Quick Morph
 * assist synthesises Down pulses until the pose class reaches MORPHED; if
 * that can never happen it just bobs her crouch for the whole safety window.
 * Suitless Samus has no morph-ball graphics and the pose machine refuses the
 * transition (see the suitType guard in SamusCrouching), so the assist must
 * not start a morph sequence for her. Before the Morph Ball is picked up the
 * same goes for everyone: Down only crouches, so the assist spammed crouch
 * (issue #36). */
int Port_Samus_CanMorph(void) {
    return gEquipment.suitType != SUIT_SUITLESS && (gEquipment.suitMiscActivation & SMF_MORPH_BALL);
}

/* How the button mapping applies this frame (issue #36: a remap also changed which button confirms
 * and cancels in the menus; the Super Metroid port maps gameplay only).
 *   0 = the buttons as they are: title, file select, pause and map screens (GM_MAP_SCREEN),
 *       cutscenes, game over, credits.
 *   1 = the mapping: in game, door transitions and room loads included, so a held charge or jump
 *       carries through a door.
 *   2 = both: in game while Samus is held still (gPreventMovementTimer: the item and save banners,
 *       which close or confirm on A/B). The physical buttons are added to the mapped ones, so A
 *       and B do what the banner says while a held mapped button (a charged beam) still counts. */
int Port_Input_RemapMode(void) {
    if (gMainGameMode != GM_INGAME) return 0;
    return gPreventMovementTimer != 0 ? 2 : 1;
}

static uint16_t ProcessButtonAction(int action, uint32_t keysHeld, uint32_t keysDown, uint32_t buttonMask, bool* outMorphPulse, bool* outDiagAim) {
    if (!(keysHeld & buttonMask)) return 0;

    switch (action) {
        case 1: { /* AUTODISPARO (RAPID FIRE) - disabled in RA hardcore mode */
                        static uint32_t sRapidCounter = 0;
            ++sRapidCounter;
            if (Port_RA_IsHardcore()) return 0;
            /* Pulse KEY_B every other frame (30 shots/sec) */
            return (sRapidCounter & 1) ? (1 << 1) : 0;
        }
        case 2: { /* MORFOSFERA RAPIDA (QUICK MORPH) - disabled in RA hardcore mode */
                        if (Port_RA_IsHardcore()) return 0;
            if (keysDown & buttonMask) {
                if (outMorphPulse) *outMorphPulse = true;
            }
            return 0;
        }
        case 3: return (1 << 1); /* DISPARO (KEY_B) */
        case 4: return (1 << 0); /* SALTO (KEY_A) */
        case 5: return (1 << 2); /* MISILES (KEY_SELECT) */
        case 6: { /* APUNTAR (KEY_L) */
            if (outDiagAim) *outDiagAim = true;
            return (1 << 9); /* KEY_L */
        }
        case 7: return (1 << 8); /* ARMAR MISILES (KEY_R) */
        case 8: return (1 << 3); /* PAUSA (KEY_START) */
        default: return 0;
    }
}

uint16_t PortInput_ApplyMapping(uint16_t gbaKeys, uint32_t heldSlots, uint32_t downSlots) {
    bool hasDiagAim = false;

    /* Outside the game (menus, pause and map, cutscenes) the mapping does not apply: A/B/L/R/
     * Start/Select reach the game as they are, so a remap never changes which button confirms
     * or cancels (issue #36), as in the Super Metroid port. While an item or save banner holds
     * Samus still they are added to the mapped ones (Port_Input_RemapMode). In game the
     * remappable buttons otherwise reach it only through ProcessButtonAction. */
    const int remapMode = Port_Input_RemapMode();
    const bool remapActive = remapMode != 0;
    if (remapMode != 1) {
        for (int i = 0; i < PORT_INPUT_SLOTS; ++i)
            if (heldSlots & (1u << i)) gbaKeys |= kPlainKeys[i];
    }

    /* Every remappable button through its action: physical button -> slot -> action -> GBA bits. */
    bool quickMorphPulse = false;
    bool bombHeld = false;
    bool jumpHeld = false;

    if (remapActive) {
        for (int i = 0; i < PORT_INPUT_SLOTS; ++i) {
            int action = Port_Config_GetButtonMapping(i);
            gbaKeys |= ProcessButtonAction(action, heldSlots, downSlots, 1u << i, &quickMorphPulse, &hasDiagAim);
            /* FIRE (B) and RAPID FIRE are what lays bombs in the morph ball. */
            if ((action == 1 || action == 3) && (heldSlots & (1u << i))) bombHeld = true;
            if (action == 4 && (heldSlots & (1u << i))) jumpHeld = true; /* JUMP (A) */
        }
    }

    /* Automatic bomb jump (port_auto_bomb.c): while the bomb button is held in the morph ball the
     * assist decides which frames B is pressed on. */
    {
                bool press = false;
        if (Port_AutoBomb_Translate(bombHeld, (gbaKeys & (1u << 1)) != 0, &press)) {
            if (press) gbaKeys |= (1u << 1);
            else gbaKeys &= ~(1u << 1);
        }
    }

    /* Diagonal aim modifier: inject virtual bit 10 into gbaKeys.
     *    SamusAimCannon (samus.c) is modified to also check bit 10. */
    if (hasDiagAim) gbaKeys |= (1u << 10);

    /* Quick Morph toggle handling. The game acts on a *fresh* Down press (gChangedInput), once
     * to crouch and once more to roll into the ball, so the assist alternates one frame pressed,
     * one released until the pose reaches the goal. It used to hold each phase for 5 frames, which
     * made the crouch and the roll two visibly separate movements; QUICK_MORPH_HOLD_FRAMES is the
     * extra frames each phase lasts (0 = a press every other frame, as fast as the game reads it). */
#define QUICK_MORPH_HOLD_FRAMES 0
    static int sQuickMorphGoalClass = -1;
    static int sQuickMorphPhaseTimer = 0;
    static bool sQuickMorphPressing = false;
    static int sQuickMorphSafetyFrames = 0;
    if (quickMorphPulse && sQuickMorphGoalClass < 0 &&
        (Port_Samus_GetPoseClass() == 2 || Port_Samus_CanMorph())) {
        /* Skip entirely when suitless and not already balled: the sequence
         * could never reach the morph goal and would just spam Down. */
        sQuickMorphGoalClass = (Port_Samus_GetPoseClass() == 2) ? 0 : 2;
        sQuickMorphPhaseTimer = 0;
        sQuickMorphPressing = false;
        sQuickMorphSafetyFrames = 120;
    }
    {
        /* Hardcore can be turned on while a sequence is mid-flight; drop it
         * so the assist never touches gameplay that counts. */
        extern bool Port_RA_IsHardcore(void);
        /* Likewise when the game leaves gameplay (pause, a banner): the Down pulses would land in
         * a menu. */
        if (sQuickMorphGoalClass >= 0 && (Port_RA_IsHardcore() || remapMode != 1)) {
            sQuickMorphGoalClass = -1;
        }
    }
    if (sQuickMorphGoalClass >= 0) {
        const uint16_t morphKey = (sQuickMorphGoalClass == 2) ? (1 << 7) : (1 << 6);
        /* Morphing while running: on the ground a running Samus reads a Down
         * press as "aim the cannon down", not "crouch -> ball", so the pulse
         * just bobs her arm until she happens to stop. Releasing left/right
         * for the handful of frames the sequence lasts brings her to a stand
         * and the Down pulse balls her up immediately. Unmorph (goal 0) needs
         * no such help. */
        if (sQuickMorphGoalClass == 2 && Port_Samus_GetPoseClass() != 2) {
            gbaKeys &= ~((1u << 4) | (1u << 5)); /* clear KEY_RIGHT | KEY_LEFT */
        }
        if (Port_Samus_GetPoseClass() == sQuickMorphGoalClass || --sQuickMorphSafetyFrames <= 0) {
            sQuickMorphGoalClass = -1;
        } else if (sQuickMorphPhaseTimer > 0) {
            --sQuickMorphPhaseTimer;
            if (sQuickMorphPressing) gbaKeys |= morphKey;
        } else if (sQuickMorphPressing) {
            sQuickMorphPressing = false;
            sQuickMorphPhaseTimer = QUICK_MORPH_HOLD_FRAMES;
        } else {
            sQuickMorphPressing = true;
            sQuickMorphPhaseTimer = QUICK_MORPH_HOLD_FRAMES;
            gbaKeys |= morphKey;
        }
    }

    /* Automatic Space Jump (port_auto_space_jump.c): while JUMP is held in a spin the assist lifts
     * and presses A on the frames the game accepts the next jump. */
    {
                bool press = false;
        if (Port_AutoSpaceJump_Translate(jumpHeld, (gbaKeys & (1u << 0)) != 0, &press)) {
            if (press) gbaKeys |= (1u << 0);
            else gbaKeys &= ~(1u << 0);
        }
    }

    return gbaKeys;
}

const char* Port_Config_GetActionName(int action, int lang) {
    switch (lang) {
        case 0: /* Japanese */
        case 1: /* Hiragana */
            switch (action) {
                case 0: return "NONE";
                case 1: return "RAPID FIRE";
                case 2: return "QUICK MORPH";
                case 3: return "FIRE (B)";
                case 4: return "JUMP (A)";
                case 5: return "MISSILES (SELECT)";
                case 6: return "AIM (L)";
                case 7: return "ARM WEAPON (R)";
                case 8: return "PAUSE (START)";
                default: return "NONE";
            }
        case 3: /* German */
            switch (action) {
                case 0: return "KEINE";
                case 1: return "DAUERFEUER";
                case 2: return "SCHNELLER MORPH";
                case 3: return "SCHIESSEN (B)";
                case 4: return "SPRINGEN (A)";
                case 5: return "RAKETEN (SELECT)";
                case 6: return "ZIELEN (L)";
                case 7: return "WAFFE WAEHLEN (R)";
                case 8: return "PAUSE (START)";
                default: return "KEINE";
            }
        case 4: /* French */
            switch (action) {
                case 0: return "AUCUN";
                case 1: return "TIR RAPIDE";
                case 2: return "MORPHING RAPIDE";
                case 3: return "TIRER (B)";
                case 4: return "SAUTER (A)";
                case 5: return "MISSILES (SELECT)";
                case 6: return "VISER (L)";
                case 7: return "ARMER MISSILE (R)";
                case 8: return "PAUSE (START)";
                default: return "AUCUN";
            }
        case 5: /* Italian */
            switch (action) {
                case 0: return "NESSUNO";
                case 1: return "FUOCO RAPIDO";
                case 2: return "MORFOSFERA RAPIDA";
                case 3: return "SPARA (B)";
                case 4: return "SALTA (A)";
                case 5: return "MISSILI (SELECT)";
                case 6: return "MIRA (L)";
                case 7: return "ARMA MISSILE (R)";
                case 8: return "PAUSA (START)";
                default: return "NESSUNO";
            }
        case 6: /* Spanish */
            switch (action) {
                case 0: return "NINGUNA";
                case 1: return "AUTODISPARO";
                case 2: return "MORFOSFERA RAPIDA";
                case 3: return "DISPARAR (B)";
                case 4: return "SALTAR (A)";
                case 5: return "MISILES (SELECT)";
                case 6: return "APUNTAR (L)";
                case 7: return "ARMAR MISILES (R)";
                case 8: return "PAUSA (START)";
                default: return "NINGUNA";
            }
        default: /* English */
            switch (action) {
                case 0: return "NONE";
                case 1: return "RAPID FIRE";
                case 2: return "QUICK MORPH";
                case 3: return "FIRE (B)";
                case 4: return "JUMP (A)";
                case 5: return "MISSILES (SELECT)";
                case 6: return "AIM (L)";
                case 7: return "ARM WEAPON (R)";
                case 8: return "PAUSE (START)";
                default: return "NONE";
            }
    }
}
