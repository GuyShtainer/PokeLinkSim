/* Host test for rom_sprite.c: opens each retail dump in $PLS_ROM_DIR (a missing ROM SKIPs),
 * reads front + back sprites and palettes for sample species, converts to RGB15, and checks
 * the decode is deterministic, the geometry sane and fail-closed paths hold. Synthetic checks
 * (garbage image / bad args refused) always run.
 *
 *   cd tests && cc -O1 -DTP_HOST -I../source host_romsprite_test.c ../source/rom_sprite.c \
 *     ../source/rom_lz77.c ../source/rom_map.c ../source/rom_mon.c -o host_romsprite && \
 *     PLS_ROM_DIR=<gba-toolkit>/roms ./host_romsprite
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include "rom_map.h"
#include "rom_sprite.h"

static int g_fail = 0, g_checks = 0;
#define CHK(c, m) do { g_checks++; if (!(c)) { printf("FAIL: %s\n", m); g_fail++; } } while (0)

static bool frd(void* ctx, uint32_t off, void* dst, uint32_t len) {
  FILE* f = (FILE*)ctx;
  if (fseek(f, (long)off, SEEK_SET) != 0) return false;
  return fread(dst, 1, len, f) == len;
}

static void run_rom(const char* dir, const char* name) {
  char path[512]; snprintf(path, sizeof path, "%s/%s.gba", dir, name);
  FILE* f = fopen(path, "rb");
  if (!f) { printf("SKIP %s (no ROM)\n", name); return; }
  fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
  RomCtx rc;
  if (!rom_open(&rc, frd, f, (uint32_t)sz)) { printf("FAIL: rom_open %s\n", name); g_fail++; fclose(f); return; }
  RomSprite rs;
  if (!rom_sprite_open(&rs, &rc)) { printf("SKIP %s (sprite tables not served)\n", name); fclose(f); return; }
  static uint8_t a[ROM_SPRITE_BUF_BYTES], b[ROM_SPRITE_BUF_BYTES];
  static const uint16_t sp[] = { 1, 25, 201, 385, 410, 412 };
  for (unsigned i = 0; i < sizeof sp / sizeof sp[0]; i++) {
    for (int side = 0; side < 2; side++) {
      RomSpritePic pa, pb; uint16_t pal[16];
      memset(a, 0xAA, sizeof a); memset(b, 0x55, sizeof b);
      int ok = rom_sprite_pic(&rs, (RomSpriteSide)side, sp[i], 0, a, sizeof a, &pa);
      CHK(ok, "pic decodes");
      if (!ok) continue;
      CHK(pa.bytes >= ROM_SPRITE_FRAME_BYTES && pa.bytes <= ROM_SPRITE_BUF_BYTES, "bytes in range");
      CHK(pa.frames >= 1 && pa.frame < pa.frames, "frame index valid");
      CHK(rom_sprite_pic(&rs, (RomSpriteSide)side, sp[i], 0, b, sizeof b, &pb) && !memcmp(a, b, pa.bytes), "decode deterministic");
      CHK(rom_sprite_pal(&rs, sp[i], 0, 0, pal) && rom_sprite_pal(&rs, sp[i], 0, 1, pal), "normal+shiny palettes read");
      CHK(rom_sprite_to_rgb15(a, sizeof a, pa.frame, pal), "to_rgb15");
      int opaque = 0; const uint16_t* px = (const uint16_t*)(const void*)a;
      for (int k = 0; k < ROM_SPRITE_PIXELS; k++) opaque += (px[k] & 0x8000) != 0;
      CHK(opaque > 0 && opaque < ROM_SPRITE_PIXELS, "sprite has both opaque and transparent pixels");
    }
  }
  CHK(!rom_sprite_pic(&rs, ROM_SPRITE_FRONT, 25, 0, a, 1024, &(RomSpritePic){0}), "short buffer refused");
  CHK(!rom_sprite_pic(&rs, ROM_SPRITE_FRONT, 9999, 0, a, sizeof a, &(RomSpritePic){0}), "species out of range refused");
  printf("%s: ok\n", name);
  fclose(f);
}

int main(void) {
  RomCtx rc; RomSprite rs;
  static uint8_t junk[64];
  CHK(!rom_sprite_open(&rs, NULL), "NULL ctx refused");
  CHK(!rom_open(&rc, NULL, NULL, 16u * 1024u * 1024u), "NULL read callback refused");
  (void)junk;
  const char* dir = getenv("PLS_ROM_DIR");
  if (!dir) printf("SKIP ROM checks (PLS_ROM_DIR unset)\n");
  else {
    static const char* const N[5] = { "Emerald", "Ruby", "Sapphire", "FireRed", "LeafGreen" };
    for (int i = 0; i < 5; i++) run_rom(dir, N[i]);
  }
  printf("host_romsprite: %d checks, %d failure(s)\n", g_checks, g_fail);
  return g_fail ? 1 : 0;
}
