#ifndef ART_DRAW_H
#define ART_DRAW_H
#include <stdint.h>
#include <stdbool.h>

/*
 * Mode-3 mon icons from the user's registered ROM (rom_art.c), for the screens that draw a
 * bitmap icon rather than an OBJ sprite (save panel, team screens, trade animation, summary
 * default). Every function returns false when no ROM art can be drawn; the caller then
 * draws its text tag, exactly as the artless build always did.
 */
typedef enum { AD_NORMAL, AD_GREY } AdMode;

/* One 32x32 / 16x16 (2x2 point-sampled) icon at (x,y), clipped to the screen. Costs one
 * ROM file read. `egg` draws the ROM's Egg icon. */
bool art_icon32(int x, int y, uint16_t species, bool egg, AdMode m);
bool art_icon16(int x, int y, uint16_t species, bool egg, AdMode m);

/* The trade animation redraws two icons every frame: read both once (arena owner AB_ANIM),
 * draw them from RAM, release. which = 0 / 1 = spA / spB. A refused arena or a failed read
 * returns false and the animation draws its tags. */
bool art_prefetch2(uint16_t spA, uint16_t spB);
bool art_icon32_prefetched(int which, int x, int y);
void art_prefetch_drop(void);

#endif /* ART_DRAW_H */
