/* adapted from PokeDNA source/fused_rom.c @ce6b63d4: PokeLinkSim record and magic, the
 * FUSE_* validity rules, the stamp salt; the bounds-checked reader keeps PokeDNA's logic.
 * Dependency-free: no tonc, no FatFs, a bounds-checked memcpy out of the cartridge window. */
#include <assert.h>
#include <string.h>
#include "fused_rom.h"

#define CART_BASE     0x08000000u
#define FR_ALIGN      512u          /* the fused ROM starts on a sector boundary           */
#define FR_ROM_BYTES  0x01000000u   /* a Gen-3 ROM is exactly 16 MiB                       */
#define FR_TAIL       0x2400u       /* 0xFF tail pad after the ROM                         */
#define FR_LIMIT      0x01400000u   /* the 20 MiB image bound                              */

#ifndef PLS_STAMP_SALT
#define PLS_STAMP_SALT 0
#endif

/* `used` stops the compiler dropping the record, but --gc-sections (gba.specs) would still
 * drop its section while nothing references it: this toolchain ignores `retain`, so the
 * Makefile roots both symbols with `-Wl,-u,...` (LDFLAGS). `aligned(4)` because the tools
 * patch its u32 fields in place. Initialised element-wise: this initialiser is the ONE copy of the magic in the whole image. Zeros except the
 * magic: the unfused state; the post-link stamp writes app_len and app_crc. */
const volatile PlsFuseRec __attribute__((used, aligned(4))) g_pls_fuse = {
  { 'P', 'L', 'S', '_', 'F', 'U', 'S', 'E' }, 0u, 0u, 0u, 0u
};

const volatile uint32_t __attribute__((used, aligned(4))) g_pls_stamp_salt = PLS_STAMP_SALT;

bool fused_rom_present(uint32_t* size_out) {
  uint32_t off = g_pls_fuse.offset;
  uint32_t sz  = g_pls_fuse.size;
  uint32_t app = g_pls_fuse.app_len;
  /* offset 0 / size 0 is the unfused state and the signal to use the SD path. Anything
   * else must satisfy every layout rule, or it is a corrupt or hand-edited record. */
  if (!off || !sz || !app) return false;
  if (off < app || (off % FR_ALIGN) != 0u) return false;
  if (sz != FR_ROM_BYTES) return false;
  if (off > FR_LIMIT || sz > FR_LIMIT - off || FR_TAIL > FR_LIMIT - off - sz) return false;
  if (size_out) *size_out = sz;
  return true;
}

bool fused_rom_read(void* ctx, uint32_t off, void* dst, uint32_t len) {
  uint32_t sz = 0u;
  (void)ctx;
  if (!dst) return false;
  if (!fused_rom_present(&sz)) return false;
  assert(sz == FR_ROM_BYTES);
  if (off > sz || len > sz - off) return false;       /* short read == failure, as FatFs */
  if (!len) return true;
  /* Cartridge ROM is readable by 8/16/32-bit loads; a plain memcpy is correct for any
   * alignment. Callers run in the main loop only, never inside an SD op. */
  memcpy(dst, (const void*)(CART_BASE + g_pls_fuse.offset + off), len);
  return true;
}
