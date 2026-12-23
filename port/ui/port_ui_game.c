/* Game-state helpers for the bottom-screen UI (port_bottom_ui.c) that read the
 * decomp's own data, shared by every platform. */
#include "types.h"
#include "gba.h"
#include "constants/block.h"
#include "structs/bg_clip.h"
#include "constants/game_state.h"
#include "data/menus/pause_screen_data.h"
#include "port_lang_gfx.h"
#include "region.h"
#include "port_gba_mem.h"

/* Per-area, per-tank-type collected counts for the bottom-screen collectibles
 * breakdown (port/ui/port_bottom_ui.c's RenderCollectiblesModal). The map's
 * "obtained item" bitmap (gMinimapTilesWithObtainedItems) only says a tile
 * had *something* collected, not what -- BgClipSetItemAsCollected (bg_clip.c)
 * is the thing that actually knows the type, and it logs every pickup (tanks
 * and major items alike) into gItemsCollected[area][0..gNumberOfItemsCollected[area]),
 * so walk that log and tally by type instead. Major items (ITEM_TYPE_ABILITY)
 * are logged too but deliberately not counted here -- this is a tank/ammo
 * breakdown, matching the per-area totals table (sTotalTanksTable) it's
 * compared against. */
void Port_GetAreaItemTypeCounts(int area, int* outEnergy, int* outMissile, int* outSuper, int* outPowerBomb) {
    *outEnergy = 0;
    *outMissile = 0;
    *outSuper = 0;
    *outPowerBomb = 0;
    if (area < 0 || area >= MAX_AMOUNT_OF_AREAS) return;

    int count = gNumberOfItemsCollected[area];
    if (count > MAX_AMOUNT_OF_ITEMS_PER_AREA) count = MAX_AMOUNT_OF_ITEMS_PER_AREA;
    for (int i = 0; i < count; i++) {
        switch (gItemsCollected[area][i].type) {
            case ITEM_TYPE_ENERGY: (*outEnergy)++; break;
            case ITEM_TYPE_MISSILE: (*outMissile)++; break;
            case ITEM_TYPE_SUPER_MISSILE: (*outSuper)++; break;
            case ITEM_TYPE_POWER_BOMB: (*outPowerBomb)++; break;
            default: break;
        }
    }
}

/* The status screen's item names (LZ77) in language `lang` (0-7, as Port_BottomUI_Language): the
 * same choice as pause_screen.c's own table. Brazilian Portuguese is the English one, patched. */
const void* PortUi_EquipmentNamesGfx(int lang) {
    switch (lang) {
        case LANGUAGE_JAPANESE: return sEquipmentNamesJapaneseGfx;
        case LANGUAGE_HIRAGANA: return sEquipmentNamesHiraganaGfx;
        case LANGUAGE_GERMAN: return REGION_IS_EU() ? sEquipmentNamesGermanGfx : sEquipmentNamesEnglishGfx;
        case LANGUAGE_FRENCH: return REGION_IS_EU() ? sEquipmentNamesFrenchGfx : sEquipmentNamesEnglishGfx;
        case LANGUAGE_ITALIAN: return REGION_IS_EU() ? sEquipmentNamesItalianGfx : sEquipmentNamesEnglishGfx;
        case LANGUAGE_SPANISH: return REGION_IS_EU() ? sEquipmentNamesSpanishGfx : sEquipmentNamesEnglishGfx;
        default: return sEquipmentNamesEnglishGfx;
    }
}

static void SwapHalfwords(u8* p, u32 size) {
#if PORT_HOST_BIG_ENDIAN
    for (u32 i = 0; i < size; i += 2) {
        const u8 b = p[i];
        p[i] = p[i + 1];
        p[i + 1] = b;
    }
#else
    (void)p;
    (void)size;
#endif
}

/* Unpacked item names -> Brazilian Portuguese, when that is the language. The patch works on
 * VRAM's order (halfwords of the host), `gfx` is in the GBA's: swapped around it on a big-endian
 * CPU. */
void PortUi_PatchEquipmentNames(int lang, u8* gfx) {
    if (lang != 7) return;
    SwapHalfwords(gfx, 0x1400);
    Port_LangGfx_Apply(PORT_LANG_GFX_EQUIPMENT_NAMES, gfx);
    SwapHalfwords(gfx, 0x1400);
}
