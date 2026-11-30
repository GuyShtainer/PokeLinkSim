/* Host test for source/rom_known.c (pls-900, F3c). No real ROM value lives here: the synthetic ROM's
 * CRC32 is computed at run time and added as a test-only row. The real-ROM case runs only when
 * PLS_ROM_DIR exists and skips otherwise (PLS_FUSE_REQUIRE=1: a missing ROM fails).
 * cc -DROM_KNOWN_HOST_TEST -I source tests/host_known_test.c source/rom_known.c source/fuse_core.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rom_known.h"
#include "fuse_core.h"

static int g_n = 0, g_ok = 0;
static void check(int c, const char* what) { g_n++; if (c) g_ok++; else printf("FAIL: %s\n", what); }

static uint32_t file_crc(const char* path, int* ok) {
  static uint8_t buf[65536];
  FILE* f = fopen(path, "rb");
  uint32_t crc = 0;
  size_t n, total = 0;
  *ok = 0;
  if (!f) return 0;
  while ((n = fread(buf, 1, sizeof buf, f)) > 0) { crc = fuse_crc32(crc, buf, (uint32_t)n); total += n; }
  fclose(f);
  *ok = total == 16u * 1024u * 1024u;
  return crc;
}

static void crc_fast_cases(void) {
  static uint8_t b[40000];
  uint32_t x = 12345u, i, len, a, c, split;
  int same = 1;
  for (i = 0; i < sizeof b; i++) { x = x * 1664525u + 1013904223u; b[i] = (uint8_t)(x >> 24); }
  for (len = 0; len < 70u; len++)                                  /* every short length, odd start */
    for (i = 0; i < 3u; i++)
      if (fuse_crc32_fast(0, b + i, len) != fuse_crc32(0, b + i, len)) same = 0;
  check(same, "fast crc == fuse_crc32, lengths 0..69 at 3 alignments");
  check(fuse_crc32_fast(0, b, 32768u) == fuse_crc32(0, b, 32768u), "fast crc == fuse_crc32 over 32 KiB");
  a = fuse_crc32(fuse_crc32(0, b, 1001u), b + 1001u, 5000u);
  split = fuse_crc32_fast(0, b, 1001u);
  c = fuse_crc32_fast(split, b + 1001u, 5000u);
  check(a == c, "fast crc chains across calls like fuse_crc32");
  check(fuse_crc32_fast(0x1234u, NULL, 0) == 0x1234u, "fast crc: NULL, len 0 keeps the running value");
}

int main(void) {
  enum { SZ = 16 * 1024 * 1024 };
  uint8_t* rom = (uint8_t*)malloc(SZ);
  uint32_t c0, c1;
  if (!rom) return 1;
  for (uint32_t i = 0; i < SZ; i++) rom[i] = (uint8_t)((i * 2654435761u) >> 24);
  c0 = fuse_crc32(0, rom, SZ);
  check(!rom_known_match("BPEE", 0, c0), "synthetic ROM is unknown before it is added");
  rom_known_test_add("BPEE", 0, c0);
  check(rom_known_match("BPEE", 0, c0), "run-time row matches");
  check(!rom_known_match("BPEE", 1, c0), "other revision refused");
  check(!rom_known_match("BPRE", 0, c0), "other game code refused");
  check(!rom_known_match("BPEE", 0, c0 ^ 1u), "other CRC refused");
  rom[SZ / 3] ^= 0x01;
  c1 = fuse_crc32(0, rom, SZ);
  check(c1 != c0 && !rom_known_match("BPEE", 0, c1), "one flipped byte is refused");
  check(!rom_known_match(NULL, 0, c0), "NULL code refused");
  check(!rom_known_match("XXXX", 0, 0), "unknown code refused");
  free(rom);
  {
    const char* dir = getenv("PLS_ROM_DIR");
    const char* g[5] = { "Emerald", "Ruby", "Sapphire", "FireRed", "LeafGreen" };
    int ran = 0;
    for (int i = 0; dir && i < 5; i++) {
      char path[512];
      uint8_t hdr[0xC0];
      int ok;
      uint32_t crc;
      FILE* f;
      snprintf(path, sizeof path, "%s/%s.gba", dir, g[i]);
      f = fopen(path, "rb");
      if (!f) continue;
      ok = fread(hdr, 1, sizeof hdr, f) == sizeof hdr;
      fclose(f);
      crc = file_crc(path, &ok);
      check(ok && rom_known_match((const char*)hdr + 0xAC, hdr[0xBC], crc), "real dump is in the table");
      hdr[0xBC] ^= 0x7F;
      check(!rom_known_match((const char*)hdr + 0xAC, hdr[0xBC], crc), "real dump with a wrong revision refused");
      ran++;
    }
    if (ran == 0) {
      if (getenv("PLS_FUSE_REQUIRE") && getenv("PLS_FUSE_REQUIRE")[0] == '1') check(0, "no real ROM found");
      else printf("SKIP real-ROM cases\n");
    }
    printf("REAL %d/5\n", ran);
  }
  crc_fast_cases();
  printf("CASES %d/%d\n", g_ok, g_n);
  return g_ok == g_n ? 0 : 1;
}
