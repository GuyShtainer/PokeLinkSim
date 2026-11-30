/* Host test for sf_trade_multi (source/savefile.c) on the real FatFs over the RAM disk.
 * Built and run by tools/build_sf_host.sh. Records, from UNMODIFIED code, the CRC32 of
 * both output saves for n = 1, 3, 6 pairs (GOLDEN_*) and the sf_read_full call counts
 * at n = 6 (L3 read-once: dry-run 4, commit 6; was 14 and 16) and the SF_ERR_DUP guard.
 * Every CRC is unchanged by L3.
 *
 * Fixtures: $PLS_FIXTURES (default tests/fixtures) POKEMON_EMER_BPEE00.sav and
 * POKEMON_FIRE_BPRE01.sav. Absent -> "SKIP no fixtures", exit 0, unless PLS_SF_REQUIRE=1
 * (then exit 1, so a gate can never pass vacuously). $PLS_SF_OUT, when set, receives the
 * committed outputs as n<N>_A.sav / n<N>_B.sav. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ff.h"
#include "crc32.h"
#include "ramdisk.h"
#include "savefile.h"

#define GOLDEN_N1_A 0x576682FFu
#define GOLDEN_N1_B 0x74F58EE6u
#define GOLDEN_N3_A 0xE94A167Cu
#define GOLDEN_N3_B 0x478641D6u
#define GOLDEN_N6_A 0xB5878D5Cu
#define GOLDEN_N6_B 0x0DA92D89u
#define READS_DRY_N6 4u
#define READS_COMMIT_N6 6u

static uint8_t g_work[G3_SAVE_FILE_SIZE];
static uint8_t g_fix[2][G3_SAVE_FILE_SIZE];
static uint32_t g_fix_len[2];
static FATFS g_fs;
static uint8_t g_mkfs_work[FF_MAX_SS * 4];
static int g_fail;

#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); g_fail++; } } while (0)

static int load_file(const char* path, uint8_t* buf, uint32_t cap, uint32_t* len) {
  FILE* f = fopen(path, "rb");
  if (!f) return 0;
  size_t n = fread(buf, 1, cap, f);
  fclose(f);
  *len = (uint32_t)n;
  return n > 0;
}

static int put_file(const char* path, const uint8_t* buf, uint32_t len) {
  FIL f; UINT bw = 0;
  if (f_open(&f, path, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return 0;
  FRESULT fr = f_write(&f, buf, len, &bw);
  f_close(&f);
  return fr == FR_OK && bw == len;
}

static int mount_fmt(BYTE fmt) {
  rd_init(65536);                                   /* 32 MiB: FAT16 (or exFAT) */
  MKFS_PARM opt = { (BYTE)(fmt | FM_SFD), 2, 1, 0, 0 };
  if (f_mkfs("", &opt, g_mkfs_work, sizeof g_mkfs_work) != FR_OK) return 0;
  return f_mount(&g_fs, "", 1) == FR_OK;
}

static int mount_fresh(void) { return mount_fmt(FM_FAT); }

static uint32_t crc_of(const char* path, uint32_t* len_out) {
  uint32_t n = 0;
  if (sf_read_full(path, g_work, sizeof g_work, &n) != SF_OK) return 0;
  if (len_out) *len_out = n;
  return crc32_update(0, g_work, n);
}

static void save_out(const char* dir, int n, const char* side, const char* path) {
  uint32_t len = 0;
  if (crc_of(path, &len) == 0) return;
  char name[512];
  snprintf(name, sizeof name, "%s/n%d_%s.sav", dir, n, side);
  FILE* f = fopen(name, "wb");
  if (f) { fwrite(g_work, 1, len, f); fclose(f); }
}

static void run_n(int n, uint32_t gold_a, uint32_t gold_b) {
  static const TradeLoc la[6] = { {TLOC_BOX,0,0,0}, {TLOC_BOX,0,0,1}, {TLOC_BOX,0,0,2},
                                  {TLOC_BOX,0,0,3}, {TLOC_PARTY,0,0,0}, {TLOC_PARTY,1,0,0} };
  static const TradeLoc lb[6] = { {TLOC_BOX,0,0,1}, {TLOC_BOX,0,0,2}, {TLOC_BOX,0,0,3},
                                  {TLOC_BOX,0,0,4}, {TLOC_PARTY,0,0,0}, {TLOC_PARTY,1,0,0} };
  CHECK(mount_fresh(), "n=%d: mount", n);
  CHECK(put_file("/a.sav", g_fix[0], g_fix_len[0]) && put_file("/b.sav", g_fix[1], g_fix_len[1]),
        "n=%d: copy fixtures", n);
  uint32_t ca0 = crc_of("/a.sav", NULL), cb0 = crc_of("/b.sav", NULL);
  unsigned long reads0 = rd_reads;

  uint32_t c0 = g_sf_read_full_calls;
  SfStatus st = sf_trade_multi("/a.sav", la, "/b.sav", lb, n, false, true, g_work, NULL);
  uint32_t dry = g_sf_read_full_calls - c0;
  CHECK(st == SF_OK, "n=%d dry-run status %d", n, (int)st);
  CHECK(crc_of("/a.sav", NULL) == ca0 && crc_of("/b.sav", NULL) == cb0, "n=%d dry-run changed a file", n);

  c0 = g_sf_read_full_calls;
  st = sf_trade_multi("/a.sav", la, "/b.sav", lb, n, true, true, g_work, NULL);
  uint32_t com = g_sf_read_full_calls - c0;
  CHECK(st == SF_OK, "n=%d commit status %d", n, (int)st);

  uint32_t ga = crc_of("/a.sav", NULL), gb = crc_of("/b.sav", NULL);
  printf("n=%d crcA=0x%08X crcB=0x%08X dry_reads=%u commit_reads=%u rd_reads=%lu\n",
         n, ga, gb, (unsigned)dry, (unsigned)com, rd_reads - reads0);
  if (!getenv("PLS_SF_CARD"))   /* PLS_SF_CARD=1: other input saves, only produce the outputs (mk_golden_card.sh) */
    CHECK(ga == gold_a, "n=%d A crc 0x%08X != golden 0x%08X", n, ga, gold_a);
  if (!getenv("PLS_SF_CARD"))
    CHECK(gb == gold_b, "n=%d B crc 0x%08X != golden 0x%08X", n, gb, gold_b);
  CHECK(ga != ca0 && gb != cb0, "n=%d commit left a save unchanged", n);
  if (n == 6) {
    CHECK(dry == READS_DRY_N6, "n=6 dry-run sf_read_full calls %u != %u", (unsigned)dry, READS_DRY_N6);
    CHECK(com == READS_COMMIT_N6, "n=6 commit sf_read_full calls %u != %u", (unsigned)com, READS_COMMIT_N6);
  }
  const char* out = getenv("PLS_SF_OUT");
  if (out && *out) { save_out(out, n, "A", "/a.sav"); save_out(out, n, "B", "/b.sav"); }
  f_mount(0, "", 0);
  rd_free();
}

static int exists(const char* p) { FILINFO fi; return f_stat(p, &fi) == FR_OK; }

/* A location repeated within one side must be refused before any read or write. */
static void run_dup(int side_b) {
  static const TradeLoc ok[3] = { {TLOC_BOX,0,0,1}, {TLOC_BOX,0,0,2}, {TLOC_BOX,0,0,3} };
  static const TradeLoc dup[3] = { {TLOC_PARTY,0,3,7}, {TLOC_BOX,0,0,2}, {TLOC_PARTY,0,0,0} };
  CHECK(mount_fresh(), "dup: mount");
  CHECK(put_file("/a.sav", g_fix[0], g_fix_len[0]) && put_file("/b.sav", g_fix[1], g_fix_len[1]),
        "dup: copy fixtures");
  uint32_t ca0 = crc_of("/a.sav", NULL), cb0 = crc_of("/b.sav", NULL);
  for (int commit = 0; commit < 2; commit++) {
    uint32_t c0 = g_sf_read_full_calls;
    SfStatus st = side_b ? sf_trade_multi("/a.sav", ok, "/b.sav", dup, 3, commit, true, g_work, NULL)
                         : sf_trade_multi("/a.sav", dup, "/b.sav", ok, 3, commit, true, g_work, NULL);
    CHECK(st == SF_ERR_DUP, "dup side %d commit %d: status %d != SF_ERR_DUP", side_b, commit, (int)st);
    CHECK(g_sf_read_full_calls == c0, "dup side %d: guard read a file", side_b);
  }
  CHECK(crc_of("/a.sav", NULL) == ca0 && crc_of("/b.sav", NULL) == cb0, "dup side %d changed a file", side_b);
  CHECK(!exists("/a.sav.bak") && !exists("/b.sav.bak") && !exists("/a.sav.tmp") && !exists("/b.sav.tmp"),
        "dup side %d left a .bak/.tmp", side_b);
  f_mount(0, "", 0);
  rd_free();
}

/* The same file under two spellings (FatFs resolves "." , a trailing dot on a folder or file name)
 * must be refused by FILE IDENTITY before any read or write, in both entry points. */
static void run_same(void) {
  static const TradeLoc l1 = {TLOC_BOX,0,0,1};
  static const TradeLoc l2[2] = { {TLOC_BOX,0,0,1}, {TLOC_BOX,0,0,2} };
  static const char* const alias[3] = { "/saves/./X.sav", "/saves./X.sav", "/saves/X.sav." };
  CHECK(mount_fresh(), "same: mount");
  CHECK(f_mkdir("/saves") == FR_OK, "same: mkdir");
  CHECK(put_file("/saves/X.sav", g_fix[0], g_fix_len[0]), "same: copy fixture");
  uint32_t c0x = crc_of("/saves/X.sav", NULL);
  for (int i = 0; i < 3; i++) {
    for (int commit = 0; commit < 2; commit++) {
      uint32_t c0 = g_sf_read_full_calls;
      SfStatus st = sf_trade_multi(alias[i], l2, "/saves/X.sav", l2, 2, commit, true, g_work, NULL);
      CHECK(st == SF_ERR_SAME, "same multi '%s' commit %d: status %d != SF_ERR_SAME", alias[i], commit, (int)st);
      st = sf_trade(alias[i], &l1, "/saves/X.sav", &l1, commit, true, g_work, NULL);
      CHECK(st == SF_ERR_SAME, "same single '%s' commit %d: status %d != SF_ERR_SAME", alias[i], commit, (int)st);
      CHECK(g_sf_read_full_calls == c0, "same '%s': the guard read a save", alias[i]);
    }
    CHECK(crc_of("/saves/X.sav", NULL) == c0x, "same '%s': the file changed", alias[i]);
    CHECK(!exists("/saves/X.sav.bak") && !exists("/saves/X.sav.tmp"), "same '%s': left a .bak/.tmp", alias[i]);
  }
  /* R4: two different EMPTY files (start cluster 0) and two missing paths are not "the same file". */
  CHECK(put_file("/saves/E1.sav", g_fix[0], 0) && put_file("/saves/E2.sav", g_fix[0], 0), "same: empty files");
  {
    SfStatus st = sf_trade_multi("/saves/E1.sav", l2, "/saves/E2.sav", l2, 2, 0, true, g_work, NULL);
    CHECK(st != SF_ERR_SAME, "same: two empty files refused as SAME");
    st = sf_trade("/saves/E1.sav", &l1, "/saves/E2.sav", &l1, 0, true, g_work, NULL);
    CHECK(st != SF_ERR_SAME, "same single: two empty files refused as SAME");
    st = sf_trade_multi("/saves/NO1.sav", l2, "/saves/NO2.sav", l2, 2, 0, true, g_work, NULL);
    CHECK(st != SF_ERR_SAME, "same: two missing paths refused as SAME");
    st = sf_trade("/saves/NO1.sav", &l1, "/saves/NO2.sav", &l1, 0, true, g_work, NULL);
    CHECK(st != SF_ERR_SAME, "same single: two missing paths refused as SAME");
  }
  f_mount(0, "", 0);
  rd_free();
}

/* R1: sf_canon_dir returns the stored spelling for every alias, and refuses non-folders. */
static void canon_case(const char* in, const char* want, const char* tag) {
  char out[300];
  bool ok = sf_canon_dir(in, out, sizeof out);
  if (want) CHECK(ok && !strcmp(out, want), "canon[%s] '%s' -> '%s' (ok=%d), want '%s'", tag, in, ok ? out : "-", ok, want);
  else CHECK(!ok, "canon[%s] '%s' accepted as '%s', want refusal", tag, in, out);
}

static void run_canon(BYTE fmt, const char* tag) {
  CHECK(mount_fmt(fmt), "canon[%s]: mount", tag);
  CHECK(f_mkdir("/saves") == FR_OK && f_mkdir("/Pokemon Saves Folder") == FR_OK, "canon[%s]: mkdir", tag);
  CHECK(f_mkdir("/Pokemon Saves Folder/Sub Dir") == FR_OK, "canon[%s]: mkdir sub", tag);
  CHECK(put_file("/saves/X.sav", g_fix[0], g_fix_len[0]), "canon[%s]: file", tag);
  canon_case("/", "/", tag);
  canon_case("/saves", "/saves", tag);
  canon_case("/SAVES", "/saves", tag);
  canon_case("//saves//", "/saves", tag);
  canon_case("/pokemon saves folder/sub dir", "/Pokemon Saves Folder/Sub Dir", tag);
  canon_case("/saves/.", NULL, tag);
  canon_case("/saves.", NULL, tag);
  canon_case("/saves/../saves", NULL, tag);
  canon_case("/saves/X.sav", NULL, tag);          /* a file, not a folder */
  canon_case("/nope", NULL, tag);
  canon_case("/saves\\x", NULL, tag);
  if (fmt == FM_FAT) canon_case("/POKEMO~1", "/Pokemon Saves Folder", tag);   /* exFAT has no 8.3 */
  f_mount(0, "", 0);
  rd_free();
}

int main(void) {
  const char* dir = getenv("PLS_FIXTURES");
  const char* req = getenv("PLS_SF_REQUIRE");
  char pa[600], pb[600];
  snprintf(pa, sizeof pa, "%s/POKEMON_EMER_BPEE00.sav", dir && *dir ? dir : "tests/fixtures");
  snprintf(pb, sizeof pb, "%s/POKEMON_FIRE_BPRE01.sav", dir && *dir ? dir : "tests/fixtures");
  const char* missing = NULL;
  if (!load_file(pa, g_fix[0], sizeof g_fix[0], &g_fix_len[0])) missing = pa;
  else if (!load_file(pb, g_fix[1], sizeof g_fix[1], &g_fix_len[1])) missing = pb;
  if (missing) {
    printf("SKIP no fixtures (%s)\n", missing);
    return (req && req[0] == '1') ? 1 : 0;
  }
  run_n(1, GOLDEN_N1_A, GOLDEN_N1_B);
  run_n(3, GOLDEN_N3_A, GOLDEN_N3_B);
  run_n(6, GOLDEN_N6_A, GOLDEN_N6_B);
  run_dup(0);
  run_dup(1);
  run_same();
  run_canon(FM_FAT, "fat");
  run_canon(FM_EXFAT, "exfat");
  if (g_fail) { printf("host_sf: %d FAILED\n", g_fail); return 1; }
  printf("host_sf: all passed\n");
  return 0;
}
