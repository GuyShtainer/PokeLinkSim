/*
 * Weak fallbacks for the box-view OBJ art (mon-icon OAM tiles + the hand cursor).
 *
 * The real, ripped-art versions are GENERATED locally and GIT-IGNORED:
 *   - source/mon_icons_oam.c + mon_icons_oam_data.s (-> mon_icon_oam_* tiles/pal)
 *   - source/hand_oam.c                              (-> hand_oam_* cursor/pal)
 * When those are present (your local / Release build), their STRONG symbols win and
 * the box shows real Pokemon icons + the hand cursor. When they're absent (a clean
 * public-source clone with no art), these WEAK stubs link instead so the project
 * still builds and runs -- the box view just draws empty cells + a software cursor
 * frame. This mirrors PokeLinkSim's existing art-free posture for mon_icons_data.h.
 *
 * Matches PokeDNA's "art ships only in the Release ROM, source stays clean" model.
 */
#include "mon_icons_oam.h"
#include "hand_oam.h"

__attribute__((weak)) const uint16_t mon_icon_oam_pal[MON_ICON_OAM_BANKS * MON_ICON_OAM_PALLEN] = { 0 };

__attribute__((weak)) int mon_icon_oam_for(uint16_t species, const uint8_t** tiles, int* bank) {
  (void)species; (void)tiles; (void)bank; return 0;        /* no icon art */
}
__attribute__((weak)) int mon_icon_oam_for_form(uint16_t species, uint8_t form,
                                                const uint8_t** tiles, int* bank) {
  (void)species; (void)form; (void)tiles; (void)bank; return 0;
}
__attribute__((weak)) int mon_icon_oam_for_form_frame(uint16_t species, uint8_t form, uint8_t frame,
                                                      const uint8_t** tiles, int* bank) {
  (void)species; (void)form; (void)frame; (void)tiles; (void)bank; return 0;
}

__attribute__((weak)) const uint8_t  hand_oam_cursor_tiles[HAND_OAM_TILES * HAND_OAM_TILE_BYTES] = { 0 };
__attribute__((weak)) const uint16_t hand_oam_pal[16] = { 0 };
