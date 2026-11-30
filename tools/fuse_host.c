/* fuse_host: the cart fuser's chunk loop on stdio (NEW, pls-901). HOST ONLY.
 *   fuse_host APP.gba ROM.gba OUT.gba     exit code = FcStatus (0 ok, 1 I/O, 2..7 refusals)
 * The 32 KiB chunk loop, the stamp check (fuse_app_crc), the plan, the patch, the magic scan
 * of the ROM and a verify pass all come from source/fuse_core.c, exactly as the cart will
 * use them; only the byte sources differ (the app file stands in for the cart memcpy).
 * Prints the output's CRC32 on success. Never ships; the magic below is this tool's own
 * copy (host binaries are never stamped). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include "fuse_core.h"

#define CHUNK 32768u
static const uint8_t k_magic[8] = { 'P','L','S','_','F','U','S','E' };

typedef struct { uint8_t* app; uint32_t app_len, rec_off; FILE* rom; uint32_t rom_len; } Src;

static uint8_t* slurp(const char* path, uint32_t* len) {
  FILE* f = fopen(path, "rb");
  uint8_t* b = NULL; long n;
  if (!f) return NULL;
  if (fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0 &&
      (b = malloc((size_t)n)) != NULL) {
    if (fread(b, 1, (size_t)n, f) == (size_t)n) *len = (uint32_t)n; else { free(b); b = NULL; }
  }
  fclose(f);
  return b;
}

static bool find_record(const uint8_t* a, uint32_t len, uint32_t* off) {
  uint32_t i, hits = 0;
  for (i = 0; i + 8u <= len; i++)
    if (memcmp(a + i, k_magic, 8) == 0) { hits++; *off = i; }
  return hits == 1u;
}

/* Fill buf with image bytes [pos, pos+n) from the span's source; scan ROM bytes. */
static FcStatus fill(const Src* s, FuseSrc src, uint32_t soff, uint8_t* buf, uint32_t n, FuseScan* scan) {
  if (src == FS_APP) { memcpy(buf, s->app + soff, n); return FC_OK; }
  if (src == FS_PAD || src == FS_TAIL) { memset(buf, 0xFF, n); return FC_OK; }
  if (fseek(s->rom, (long)soff, SEEK_SET) != 0 || fread(buf, 1, n, s->rom) != n) return FC_IO;
  return fuse_scan(scan, k_magic, buf, n) ? FC_MAGIC_IN_ROM : FC_OK;
}

static FcStatus stream(const Src* s, const FusePlan* p, FILE* out, uint32_t* crc_out) {
  static uint8_t buf[CHUNK];
  FuseScan scan; FuseSrc src; uint32_t pos = 0, n, soff, crc = 0;
  memset(&scan, 0, sizeof scan);
  while ((n = fuse_span(p, pos, CHUNK, &src, &soff)) != 0u) {
    FcStatus st = fill(s, src, soff, buf, n, &scan);
    if (st != FC_OK) return st;
    fuse_patch(p, pos, buf, n);
    crc = fuse_crc32(crc, buf, n);
    if (fwrite(buf, 1, n, out) != n) return FC_IO;
    pos += n;
  }
  if (pos != p->total) return FC_IO;
  *crc_out = crc;
  return FC_OK;
}

/* Verify pass: re-read the output and compare with a regeneration from the sources. */
static FcStatus verify(const Src* s, const FusePlan* p, const char* path, uint32_t want_crc) {
  static uint8_t exp[CHUNK], got[CHUNK];
  FILE* f = fopen(path, "rb");
  FuseScan scan; FuseSrc src; uint32_t pos = 0, n, soff, crc = 0;
  FcStatus st = FC_OK;
  if (!f) return FC_IO;
  memset(&scan, 0, sizeof scan);
  while (st == FC_OK && (n = fuse_span(p, pos, CHUNK, &src, &soff)) != 0u) {
    st = fill(s, src, soff, exp, n, &scan);
    if (st == FC_OK) {
      fuse_patch(p, pos, exp, n);
      if (fread(got, 1, n, f) != n || memcmp(got, exp, n) != 0) st = FC_IO;
      crc = fuse_crc32(crc, got, n);
    }
    pos += n;
  }
  if (st == FC_OK && (crc != want_crc || fgetc(f) != EOF)) st = FC_IO;
  fclose(f);
  return st;
}

static FcStatus open_and_plan(const char* app_path, const char* rom_path, Src* s, FusePlan* p) {
  uint8_t rom_hdr[0xC0];
  uint32_t crc = 0, pos, n;
  s->app = slurp(app_path, &s->app_len);
  s->rom = fopen(rom_path, "rb");
  if (!s->app || !s->rom || s->app_len < 0xC0u) return FC_IO;
  if (fseek(s->rom, 0, SEEK_END) != 0) return FC_IO;
  s->rom_len = (uint32_t)ftell(s->rom);
  memset(rom_hdr, 0, sizeof rom_hdr);
  if (fseek(s->rom, 0, SEEK_SET) != 0) return FC_IO;
  if (s->rom_len >= sizeof rom_hdr && fread(rom_hdr, 1, sizeof rom_hdr, s->rom) != sizeof rom_hdr) return FC_IO;
  if (!find_record(s->app, s->app_len, &s->rec_off)) return FC_BAD_APP;
  for (pos = 0; pos < s->app_len; pos += n) {                /* the cart's chunked stamp check */
    n = s->app_len - pos < CHUNK ? s->app_len - pos : CHUNK;
    crc = fuse_app_crc(crc, pos, s->app + pos, n, s->rec_off);
  }
  return fuse_plan(k_magic, s->app_len, s->rec_off, s->app, s->app + s->rec_off, crc, rom_hdr,
                   s->rom_len, p);
}

int main(int argc, char** argv) {
  Src s; FusePlan p; FcStatus st; FILE* out; uint32_t crc = 0;
  if (argc != 4) { fprintf(stderr, "usage: fuse_host APP.gba ROM.gba OUT.gba\n"); return FC_IO; }
  memset(&s, 0, sizeof s);
  st = open_and_plan(argv[1], argv[2], &s, &p);
  if (st != FC_OK) { fprintf(stderr, "fuse_host: refused (%d)\n", (int)st); return (int)st; }
  out = fopen(argv[3], "wb");
  if (!out) return FC_IO;
  st = stream(&s, &p, out, &crc);
  if (fclose(out) != 0 && st == FC_OK) st = FC_IO;
  if (st == FC_OK) st = verify(&s, &p, argv[3], crc);
  if (st != FC_OK) { remove(argv[3]); fprintf(stderr, "fuse_host: failed (%d)\n", (int)st); return (int)st; }
  printf("CRC32: %08X\n", (unsigned)crc);
  return 0;
}
