/* Size pins for the ROM-art reader structs (measured on arm-none-eabi, PLAN section 0).
 * A layout change fails the GBA build here instead of silently growing IWRAM.
 * Host builds have 64-bit pointers, so the pins apply to the ARM build only. */
#ifdef __arm__
#include <stdint.h>
#include "rom_map.h"
#include "rom_mon.h"
#include "rom_wallpaper.h"
#include "rom_hand.h"

_Static_assert(sizeof(RomCtx) == 352, "RomCtx size");
_Static_assert(sizeof(RomMon) == 20, "RomMon size");
_Static_assert(sizeof(RomWallpaper) == 12, "RomWallpaper size");
_Static_assert(sizeof(RomHand) == 20, "RomHand size");
#endif
