#ifndef ROM_LZ77_H
#define ROM_LZ77_H

/* Streaming GBA LZ77 (LZ10) decoder over a RomCtx -- the three entry points
 * rom_wallpaper.c needs. Extracted verbatim from PokeDNA map_render.c @ce6b63d4
 * (see rom_lz77.c); pure C, no GBA headers. */

#include <stdint.h>
#include <stdbool.h>
#include "rom_map.h"

/* Header size of the LZ10 blob at ROM address `addr` (declared output bytes), or 0 when the
 * header is unreadable or the type byte is not 0x10. */
uint32_t mr_lz77_size(const RomCtx* rom, uint32_t addr);

/* Decode the LZ10 blob at `addr` into dst, never writing more than dst_cap. Returns the
 * bytes produced, or 0 on a malformed stream / overrun / read failure. */
uint32_t mr_lz77(const RomCtx* rom, uint32_t addr, uint8_t* dst, uint32_t dst_cap);

/* Same, but pulls the compressed input through a caller window (`win`/`win_bytes`) instead
 * of a 64-B stack buffer; win = 0, win_bytes = 0 is exactly mr_lz77(). */
uint32_t mr_lz77_w(const RomCtx* rom, uint32_t addr, uint8_t* dst, uint32_t dst_cap,
                   uint8_t* win, uint32_t win_bytes);

#endif /* ROM_LZ77_H */
