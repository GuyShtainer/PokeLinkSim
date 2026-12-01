/* Host test for source/fuse_sd.c (the on-cart fuse engine) on the real FatFs over the RAM
 * disk, every case on FAT32 and on exFAT. Built and run by tools/build_fusesd_host.sh.
 * Output: one "CASE <name>_<fs> PASS|FAIL: <why>" line per case, then "CASES p/t".
 * Exit 1 on any FAIL.
 *
 * Nothing ROM-derived lives here: the 16 MiB "ROM" is generated at run time (a xorshift
 * stream behind a retail-shaped 0xC0 header), as is the 233,000 B stamped "app".
 * Env: FUSE_SCRATCH (a dir; unused by the cases that stay in memory, kept for the gate). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <signal.h>
#include <unistd.h>

#include "ff.h"
#include "crc32.h"
#include "ramdisk.h"
#include "fuse_core.h"
#include "fuse_sd.h"

#define APP_LEN   233000u
#define REC_OFF   0x1C0u
#define SECTORS   131072u            /* 64 MiB */
#define APP_DIR   "/pokelinksim"
#define TMP       APP_DIR "/fuse.tmp"
#define OUT       APP_DIR "/PokeLinkSim.gba"
#define APP_PATH  "/gba/PokeLinkSim-artless.gba"
#define PAT       "/PATCH/PokeLinkSim.pat"

static const uint8_t MAGIC[8] = { 'P','L','S','_','F','U','S','E' };
static const char* KN[2] = { "fat32", "exfat" };

static uint8_t* g_app;
static uint8_t* g_rom;
static uint8_t* g_expect;
static uint8_t* g_got;
static FusePlan g_plan;
static uint32_t g_expect_crc, g_app_crc;
static uint8_t g_scr[FUSE_RUN_SCRATCH + 64] __attribute__((aligned(4)));
static uint8_t g_loc[FUSE_LOC_SCRATCH + 64] __attribute__((aligned(4)));
static FATFS g_fs;
static uint8_t g_work[65536];
static unsigned g_chg[SECTORS];
static int g_pass, g_total, g_fail;
static int g_kind;

static void report(const char* name, int k, const char* why) {
  g_total++;
  if (why) { g_fail++; printf("CASE %s_%s FAIL: %s\n", name, KN[k], why); }
  else     { g_pass++; printf("CASE %s_%s PASS\n", name, KN[k]); }
}
static void check(const char* name, bool ok, const char* why) { report(name, g_kind, ok ? NULL : why); }

static void put32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }

/* ---- synthetic inputs ------------------------------------------------------------------ */

static void mk_hdr(uint8_t h[0xC0], const char* title, const char* code, uint8_t ver, uint8_t fixed) {
  memset(h, 0, 0xC0);
  memcpy(h + 0xA0, title, strlen(title) < 12 ? strlen(title) : 12);
  memcpy(h + 0xAC, code, 4); h[0xB2] = fixed; h[0xBC] = ver;
}

static void mk_inputs(void) {
  uint32_t i, x = 0x2545F491u, hits = 0;
  FuseScan sc; uint8_t hdr[0xC0];
  g_app = malloc(APP_LEN); g_rom = malloc(FUSE_ROM_BYTES);
  g_expect = malloc(FUSE_LIMIT); g_got = malloc(FUSE_LIMIT + 1048576u);
  if (!g_app || !g_rom || !g_expect || !g_got) { perror("malloc"); exit(2); }
  for (i = 0; i < APP_LEN; i++) g_app[i] = (uint8_t)(i * 7u + (i >> 8));
  memcpy(g_app + 0xA0, "PokeLinkSim", 12);
  memcpy(g_app + REC_OFF, MAGIC, 8);
  for (i = 0; i + 512u <= APP_LEN; i += 512u) memcpy(g_app + i + 0x1F0, "SYNTH-A!", 8);
  memset(g_app + REC_OFF + 8, 0, 16);
  g_app_crc = fuse_app_crc(0, 0, g_app, APP_LEN, REC_OFF);
  put32(g_app + REC_OFF + 16, APP_LEN); put32(g_app + REC_OFF + 20, g_app_crc);
  for (i = 0; i < FUSE_ROM_BYTES; i += 4u) {
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    put32(g_rom + i, x);
  }
  for (i = 0; i + 512u <= FUSE_ROM_BYTES; i += 512u) memcpy(g_rom + i + 0x1F0, "SYNTH-R!", 8);
  mk_hdr(hdr, "POKEMON EMER", "BPEE", 0, 0x96);
  memcpy(g_rom, hdr, 0xC0);
  memset(&sc, 0, sizeof sc);
  for (i = 0; i < FUSE_ROM_BYTES; i += 32768u) if (fuse_scan(&sc, MAGIC, g_rom + i, 32768u)) hits++;
  if (hits) { fprintf(stderr, "synthetic ROM holds the magic\n"); exit(2); }
  {
    uint32_t crc = fuse_app_crc(0, 0, g_app, APP_LEN, REC_OFF);
    if (fuse_plan(MAGIC, APP_LEN, REC_OFF, g_app, g_app + REC_OFF, crc, g_rom, FUSE_ROM_BYTES, &g_plan) != FC_OK) {
      fprintf(stderr, "fuse_plan refused the synthetic inputs\n"); exit(2);
    }
  }
  /* the reference image, built without fuse_span/fuse_patch */
  {
    uint32_t rom_off = (APP_LEN + 511u) / 512u * 512u;
    memset(g_expect, 0xFF, FUSE_LIMIT);
    memcpy(g_expect, g_app, APP_LEN);
    put32(g_expect + REC_OFF + 8, rom_off); put32(g_expect + REC_OFF + 12, FUSE_ROM_BYTES);
    memcpy(g_expect + rom_off, g_rom, FUSE_ROM_BYTES);
    if (g_plan.rom_off != rom_off || g_plan.total != rom_off + FUSE_ROM_BYTES + FUSE_TAIL) {
      fprintf(stderr, "plan disagrees with the reference layout\n"); exit(2);
    }
    g_expect_crc = crc32_update(0, g_expect, g_plan.total);
  }
}

/* ---- the card ---------------------------------------------------------------------------- */

static bool mk_card(int k) {
  MKFS_PARM opt = { (BYTE)((k == 0 ? FM_FAT32 : FM_EXFAT) | FM_SFD), 2, 0, 0, 0 };
  g_kind = k;
  rd_init(SECTORS);
  if (f_mkfs("", &opt, g_work, sizeof g_work) == FR_OK && f_mount(&g_fs, "", 1) == FR_OK &&
      f_mkdir(APP_DIR) == FR_OK && f_mkdir("/gba") == FR_OK) return true;
  report("mk_card_setup", k, "mkfs/mount/mkdir failed");   /* a failed setup is a FAIL, never a silent return */
  return false;
}

static bool remount(void) {
  rd_cut_sectors = -1; rd_cut_fired = 0; rd_cut_torn = 0; rd_lie_writes = 0; rd_lie_after = -1;
  rd_fail_at = -1; rd_fail_read_at = -1; rd_fail_reads_after = -1; rd_fail_write_in = 0;
  return f_mount(&g_fs, "", 1) == FR_OK;
}

/* review 2 N2: FSInfo / the cached count is blind to a FAT32 leak; recount the FAT. */
static DWORD free_scan(void) {
  FATFS* f; DWORD n = 0;
  if (f_getfree("", &n, &f) != FR_OK) return 0xFFFFFFFFu;
  f->free_clst = 0xFFFFFFFFu;
  if (f_getfree("", &n, &f) != FR_OK) return 0xFFFFFFFEu;
  return n;
}

static bool exists(const char* p) { FILINFO fi; return f_stat(p, &fi) == FR_OK; }

static bool put_file(const char* path, const uint8_t* buf, uint32_t len) {
  FIL f; UINT bw = 0;
  if (f_open(&f, path, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return false;
  FRESULT fr = len ? f_write(&f, buf, len, &bw) : FR_OK;
  return f_close(&f) == FR_OK && fr == FR_OK && bw == len;
}

/* A big file made with f_expand (contiguous, content unspecified), optionally with a header. */
static bool big_file(const char* path, uint32_t bytes, const uint8_t* hdr) {
  FIL f; UINT bw = 0; bool ok;
  if (f_open(&f, path, FA_CREATE_ALWAYS | FA_WRITE | FA_READ) != FR_OK) return false;
  ok = f_expand(&f, bytes, 1) == FR_OK;
  if (ok && hdr) ok = f_write(&f, hdr, 0xC0, &bw) == FR_OK && bw == 0xC0;
  return f_close(&f) == FR_OK && ok;
}

static bool read_file(const char* path, uint8_t* dst, uint32_t cap, uint32_t* len) {
  FIL f; uint32_t n = 0; UINT br;
  if (f_open(&f, path, FA_READ) != FR_OK) return false;
  while (n < cap) {
    uint32_t want = cap - n > 65536u ? 65536u : cap - n;
    if (f_read(&f, dst + n, want, &br) != FR_OK) { f_close(&f); return false; }
    if (br == 0) break;
    n += br;
  }
  f_close(&f);
  *len = n;
  return true;
}

static bool file_is_image(const char* path) {
  uint32_t n = 0;
  return read_file(path, g_got, FUSE_LIMIT + 1024u, &n) && n == g_plan.total && memcmp(g_got, g_expect, n) == 0;
}

static uint32_t file_crc(const char* path, uint32_t* len) {
  uint32_t n = 0;
  if (!read_file(path, g_got, FUSE_LIMIT + 1024u, &n)) { *len = 0; return 0; }
  *len = n;
  return crc32_update(0, g_got, n);
}

/* sectors changed since rd_snapshot() that hold a synthetic app or ROM sector */
static unsigned data_sectors_changed(void) {
  unsigned n = rd_changed(g_chg, SECTORS), i, hits = 0;
  if (n > SECTORS) n = SECTORS;
  for (i = 0; i < n; i++) {
    const unsigned char* s = rd_sector(g_chg[i]);
    if (s && memcmp(s + 0x1F0, "SYNTH-", 6) == 0) hits++;
  }
  return hits;
}

/* ---- the job -------------------------------------------------------------------------------- */

typedef bool (*TickHook)(int ph, uint32_t done, uint32_t total, int n);
static TickHook g_th;
static bool (*g_reopen_hook)(void);
static int g_tn, g_reopen_calls;
static long g_cut_k;

static bool app_cb(uint32_t off, void* dst, uint32_t len) {
  if (off > APP_LEN || len > APP_LEN - off) return false;
  memcpy(dst, g_app + off, len);
  return true;
}
static bool rom_cb(void* ctx, uint32_t off, void* dst, uint32_t len) {
  (void)ctx;
  if (off > FUSE_ROM_BYTES || len > FUSE_ROM_BYTES - off) return false;
  memcpy(dst, g_rom + off, len);
  return true;
}
static bool tick_cb(int ph, uint32_t done, uint32_t total, void* ctx) {
  int n = g_tn++;
  (void)ctx;
  return g_th ? g_th(ph, done, total, n) : true;
}
static bool reopen_cb(void* ctx) {
  (void)ctx;
  g_reopen_calls++;
  return g_reopen_hook ? g_reopen_hook() : true;
}

static FuseJob mk_job(void) {
  FuseJob j;
  memset(&j, 0, sizeof j);
  j.plan = &g_plan; j.app = app_cb; j.rom = rom_cb; j.fs = &g_fs;
  j.reopen = reopen_cb; j.app_path = APP_PATH; j.tmp = TMP; j.out = OUT; j.pat = PAT;
  j.scratch = g_scr; j.scratch_len = FUSE_RUN_SCRATCH; j.tick = tick_cb;
  return j;
}

static FuStatus run(FuseResult* r) {
  FuseJob j = mk_job();
  g_tn = 0; g_reopen_calls = 0;
  return fuse_sd_run(&j, r);
}
static FuStatus run_job(const FuseJob* j, FuseResult* r) { g_tn = 0; g_reopen_calls = 0; return fuse_sd_run(j, r); }

static void clear_hooks(void) { g_th = 0; g_reopen_hook = 0; }

/* ---- tick hooks ------------------------------------------------------------------------------ */

static unsigned long g_w0, g_wlast;
static int g_phase_seq[64], g_phase_n, g_finish_ticks;
static bool h_count(int ph, uint32_t done, uint32_t total, int n) {
  (void)total;
  if (n == 0) g_w0 = rd_writes;
  g_wlast = rd_writes;
  if (g_phase_n == 0 || g_phase_seq[g_phase_n - 1] != ph) { if (g_phase_n < 64) g_phase_seq[g_phase_n++] = ph; }
  if (ph == FUSE_PH_FINISH && done < 64u) g_finish_ticks++;
  return true;
}
static bool h_cut(int ph, uint32_t done, uint32_t total, int n) {
  (void)ph; (void)done; (void)total;
  if (n == 0) rd_cut_sectors = g_cut_k;
  return true;
}
static bool h_fail3(int ph, uint32_t done, uint32_t total, int n) {
  (void)ph; (void)done; (void)total;
  if (n == 3) rd_fail_at = 0;
  return true;
}
static bool h_lie2(int ph, uint32_t done, uint32_t total, int n) {
  (void)ph; (void)done; (void)total;
  if (n == 2) rd_lie_after = 0;
  return true;
}
static bool h_cancel5(int ph, uint32_t done, uint32_t total, int n) {
  (void)ph; (void)done; (void)total;
  return n != 5;
}
static bool h_lie_after_check(int ph, uint32_t done, uint32_t total, int n) {
  (void)n;
  if (ph == FUSE_PH_CHECK && done == total) rd_lie_writes = 1;
  return true;
}
static bool h_readfail(int ph, uint32_t done, uint32_t total, int n) {
  (void)total; (void)n;
  if (ph == FUSE_PH_FINISH && done == 0) rd_fail_read_at = 0;
  return true;
}

static long g_swap_n;
static bool h_swapfail(int ph, uint32_t done, uint32_t total, int n) {
  (void)n;
  if (ph == FUSE_PH_CHECK && done == total) rd_fail_at = g_swap_n;
  return true;
}

/* ---- reopen hooks ------------------------------------------------------------------------------ */

static bool rh_fail(void) { return false; }
static bool rh_tmp(void) { return put_file(TMP, (const uint8_t*)"x", 1); }
static bool rh_trunc(void) {
  FIL f; bool ok;
  if (f_open(&f, OUT, FA_WRITE) != FR_OK) return false;
  ok = f_lseek(&f, g_plan.total - 512u) == FR_OK && f_truncate(&f) == FR_OK;
  return f_close(&f) == FR_OK && ok;
}

static bool rh_flip(void) {
  FIL f; uint8_t b = 0; UINT n = 0; bool ok;
  if (f_open(&f, OUT, FA_READ | FA_WRITE) != FR_OK) return false;
  ok = f_lseek(&f, 5u * 1048576u + 7u) == FR_OK && f_read(&f, &b, 1, &n) == FR_OK && n == 1;
  b ^= 0x5A;
  ok = ok && f_lseek(&f, 5u * 1048576u + 7u) == FR_OK && f_write(&f, &b, 1, &n) == FR_OK && n == 1;
  return f_close(&f) == FR_OK && ok;
}

/* ---- cases -------------------------------------------------------------------------------------- */

static void t_happy(int k) {
  FuseResult r; FuStatus st; uint32_t len = 0;
  int i; bool seq = true;
  if (!mk_card(k)) { report("card", k, "mkfs/mount failed"); return; }
  clear_hooks(); g_th = h_count; g_phase_n = 0; g_finish_ticks = 0;
  st = run(&r);
  clear_hooks();
  check("happy_status", st == FU_OK && r.st == FU_OK && r.why == UV_NONE, "run did not end FU_OK");
  check("happy_bytes_equal_reference", file_is_image(OUT), "fused file differs from the host-built reference image");
  check("happy_crc_runs_clean", r.crc32 == g_expect_crc && r.runs == 1u && !exists(TMP) && r.pat_cleared,
        "crc/runs/tmp/pat_cleared wrong");
  for (i = 1; i < g_phase_n; i++) if (g_phase_seq[i] < g_phase_seq[i - 1]) seq = false;
  check("happy_ticks_in_phase_order", seq && g_phase_n == 4 && g_phase_seq[0] == FUSE_PH_PREPARE &&
        g_phase_seq[3] == FUSE_PH_FINISH && g_finish_ticks >= 16 && g_reopen_calls == 1, "phases wrong");
  (void)len;
}

static void t_io_fail(int k) {
  FuseResult r; FuStatus st;
  if (!mk_card(k)) return;
  g_th = h_fail3; st = run(&r); clear_hooks();
  check("io_fail_chunk3", st == FU_IO && r.fail_at == 3u * FUSE_CHUNK, "want FU_IO at the 4th chunk");
  check("io_fail_leaves_nothing", !exists(TMP) && !exists(OUT), "tmp or out left behind");
}

static void t_lie(int k) {
  FuseResult r; FuStatus st; uint32_t before, len;
  if (!mk_card(k)) return;
  g_th = h_lie2; st = run(&r); clear_hooks();
  remount();
  check("lie_in_data_verify", st == FU_VERIFY && r.fail_at >= 2u * FUSE_CHUNK && r.fail_at < 3u * FUSE_CHUNK,
        "want FU_VERIFY inside chunk 2");
  check("lie_in_data_no_out", !exists(OUT), "out exists after a failed check");
  /* old output present + verify failure -> old intact */
  if (!mk_card(k)) return;
  st = run(&r);
  before = file_crc(OUT, &len);
  g_th = h_lie2; st = run(&r); clear_hooks();
  remount();
  check("verify_fail_old_output_intact", st == FU_VERIFY && file_crc(OUT, &len) == before && len == g_plan.total,
        "old output changed by a failed run");
}

static unsigned long dry_count(void) {
  FuseResult r;
  if (!mk_card(g_kind)) return 0;
  g_th = h_count; g_phase_n = 0;
  (void)run(&r); clear_hooks();
  return g_wlast - g_w0;
}

static void t_balance(int k) {
  static const char* nm[4] = { "balance_cut_1", "balance_cut_64", "balance_cut_mid", "balance_cut_last1" };
  char name[48]; unsigned long cnt, cuts[4]; int c;
  g_kind = k;
  cnt = dry_count();
  cuts[0] = 1; cuts[1] = 64; cuts[2] = cnt / 2; cuts[3] = cnt > 1 ? cnt - 1 : 1;
  for (c = 0; c < 4; c++) {
    FuseResult r; FuStatus st, st2; DWORD start, end; bool good, shared = false;
    if (!mk_card(k)) return;
    start = free_scan();
    g_cut_k = (long)cuts[c]; g_th = h_cut;
    st = run(&r); (void)st;
    clear_hooks();
    remount();
    st2 = run(&r);
    good = (st2 == FU_OK && file_is_image(OUT));
    if (good) { (void)f_unlink(OUT); (void)f_unlink(TMP); }
    else if (st2 == FU_SHARED_CHAIN && exists(TMP) && exists(OUT)) shared = true;   /* torn rename, caught by step 1 */
    end = free_scan();
    snprintf(name, sizeof name, "%s", nm[c]);
    if (shared) {
      DWORD nc = (g_plan.total + (uint32_t)g_fs.csize * 512u - 1u) / ((uint32_t)g_fs.csize * 512u);
      report(name, k, end == start - nc ? NULL : "shared chain: free is not start minus one image");
    } else {
      char why[96];
      snprintf(why, sizeof why, "rerun st=%d, free %u -> %u (cut %lu of %lu)", (int)st2, (unsigned)start, (unsigned)end, cuts[c], cnt);
      report(name, k, (good && end == start) ? NULL : why);
    }
  }
}

static bool fill_card_to(uint32_t keep_bytes) {
  DWORD fr = free_scan(); uint32_t csz = (uint32_t)g_fs.csize * 512u; uint32_t keep = (keep_bytes + csz - 1u) / csz;
  FIL f; bool ok;
  if (fr <= keep + 4u) return false;
  if (f_open(&f, "/FILLER.BIN", FA_CREATE_ALWAYS | FA_WRITE | FA_READ) != FR_OK) return false;
  ok = f_expand(&f, (FSIZE_t)(fr - keep) * csz, 1) == FR_OK;
  return f_close(&f) == FR_OK && ok;
}

static void t_full(int k) {
  FuseResult r; FuStatus st; DWORD before;
  if (!mk_card(k)) return;
  if (!fill_card_to(8u * 1024u * 1024u)) { report("full_card_setup", k, "could not fill the card"); return; }
  before = free_scan();
  rd_snapshot();
  st = run(&r);
  check("full_card_no_space", st == FU_NO_SPACE, "want FU_NO_SPACE");
  check("full_card_no_data_writes", data_sectors_changed() == 0u && !exists(TMP) && !exists(OUT) && free_scan() == before,
        "data sector written, tmp left or space not returned");
}

/* R free fragments of exactly the clusters the image needs, separated by used clusters. */
static bool frag_layout_x(uint32_t runs_wanted, uint32_t mult) {
  uint32_t csz = (uint32_t)g_fs.csize * 512u, nc = (g_plan.total + csz - 1u) / csz;
  uint32_t h = nc * mult / runs_wanted, i; char nm[16]; FIL f;
  for (i = 0; i < runs_wanted; i++) {
    uint32_t hc = (i + 1u == runs_wanted) ? nc * mult - (runs_wanted - 1u) * h : h;
    snprintf(nm, sizeof nm, "/H%03u", (unsigned)i);
    if (f_open(&f, nm, FA_CREATE_ALWAYS | FA_WRITE | FA_READ) != FR_OK) return false;
    if (f_expand(&f, (FSIZE_t)hc * csz, 1) != FR_OK) { f_close(&f); return false; }
    if (f_close(&f) != FR_OK) return false;
    snprintf(nm, sizeof nm, "/S%03u", (unsigned)i);
    if (f_open(&f, nm, FA_CREATE_ALWAYS | FA_WRITE | FA_READ) != FR_OK) return false;
    if (f_expand(&f, csz, 1) != FR_OK) { f_close(&f); return false; }
    if (f_close(&f) != FR_OK) return false;
  }
  {
    DWORD rest = free_scan();
    if (rest > 0) {
      if (f_open(&f, "/FILL.BIN", FA_CREATE_ALWAYS | FA_WRITE | FA_READ) != FR_OK) return false;
      if (f_expand(&f, (FSIZE_t)rest * csz, 1) != FR_OK) { f_close(&f); return false; }
      if (f_close(&f) != FR_OK) return false;
    }
  }
  for (i = 0; i < runs_wanted; i++) {
    snprintf(nm, sizeof nm, "/H%03u", (unsigned)i);
    if (f_unlink(nm) != FR_OK) return false;
  }
  return free_scan() == nc * mult;
}
static bool frag_layout(uint32_t runs_wanted) { return frag_layout_x(runs_wanted, 1u); }

static void t_frag(int k) {
  static const uint32_t rr[3] = { 60, 61, 64 };
  FuseResult r; FuStatus st; DWORD before; char nm[40]; int i;
  for (i = 0; i < 3; i++) {
    if (!mk_card(k)) return;
    snprintf(nm, sizeof nm, "frag_%u_layout", (unsigned)rr[i]);
    if (!frag_layout(rr[i])) { report(nm, k, "could not build the fragment layout"); continue; }
    before = free_scan();
    rd_snapshot();
    st = run(&r);
    if (rr[i] == 60) {
      check("frag_60_ok", st == FU_OK && r.runs == 60u && file_is_image(OUT), "60 runs must pass");
    } else if (rr[i] == 61) {
      check("frag_61_refused", st == FU_FRAGMENTED && r.runs == 61u, "61 runs must be FU_FRAGMENTED");
      check("frag_61_no_data_written", data_sectors_changed() == 0u && !exists(TMP) && !exists(OUT) && free_scan() == before,
            "data written, tmp left or space not returned");
    } else {
      check("frag_64_refused", st == FU_FRAGMENTED && r.runs > 63u, "more than 63 runs must be FU_FRAGMENTED");
      check("frag_64_no_data_written", data_sectors_changed() == 0u && !exists(TMP) && free_scan() == before,
            "data written, tmp left or space not returned");
    }
  }
}

static void t_cancel(int k) {
  FuseResult r; FuStatus st; DWORD start;
  if (!mk_card(k)) return;
  start = free_scan();
  g_th = h_cancel5; st = run(&r); clear_hooks();
  check("cancel_tick5", st == FU_CANCELLED && !exists(TMP) && !exists(OUT), "cancel left files or wrong status");
  check("cancel_balance", free_scan() == start, "space not returned after a cancel");
}

static void t_magic(int k) {
  FuseResult r; FuStatus st; uint8_t save[8]; uint32_t at = 3u * FUSE_CHUNK - 4u;
  if (!mk_card(k)) return;
  memcpy(save, g_rom + at, 8); memcpy(g_rom + at, MAGIC, 8);        /* straddles a chunk edge */
  st = run(&r);
  memcpy(g_rom + at, save, 8);
  check("magic_in_rom", st == FU_MAGIC_IN_ROM && !exists(TMP) && !exists(OUT), "magic in the ROM must stop the fuse");
}

static void t_swallowed(int k) {
  FuseResult r; FuStatus st; uint32_t before, len, l2;
  /* no old output: unlink finds nothing, the rename is swallowed, tmp is all that is left */
  if (!mk_card(k)) return;
  g_th = h_lie_after_check; st = run(&r); clear_hooks();
  remount();
  check("rename_swallowed_unverified", st == FU_UNVERIFIED && r.why == UV_TMP_LEFT && !r.pat_cleared, "want FU_UNVERIFIED / UV_TMP_LEFT");
  check("rename_swallowed_tmp_kept", exists(TMP) && !exists(OUT), "tmp must survive, out absent");
  /* an old output: the swallowed unlink makes the rename collide; both entries stay */
  if (!mk_card(k)) return;
  (void)run(&r);
  before = file_crc(OUT, &len);
  g_th = h_lie_after_check; st = run(&r); clear_hooks();
  remount();
  check("unlink_swallowed_old_intact", st == FU_SWAP && exists(TMP) && exists(OUT) && file_crc(OUT, &l2) == before && l2 == len,
        "an entry vanished or the old output changed");
}

/* M1: an honest write error from step 6 on keeps the verified tmp (or the new out), never both gone. */
static void t_swap_fail(int k) {
  FuseResult r; FuStatus st; DWORD start; long n; int with_old, bad = 0, nswap = 0, nok = 0;
  char why[120] = "";
  for (with_old = 0; with_old < 2; with_old++) {
    for (n = 0; n < 24; n++) {
      bool good = true;
      if (!mk_card(k)) return;
      if (with_old && run(&r) != FU_OK) { report("swap_fail_setup", k, "setup run"); return; }
      start = free_scan();
      g_swap_n = n; g_th = h_swapfail; st = run(&r); clear_hooks();
      remount();
      if (st == FU_SWAP) { nswap++; good = file_is_image(TMP) && r.fail_at == 0u; }
      else if (st == FU_OK) { nok++; good = file_is_image(OUT) && !exists(TMP); }
      else good = false;                                   /* FU_IO etc. is the old bug */
      if (good) {                                          /* the rerun finishes the job */
        st = run(&r);
        good = st == FU_OK && file_is_image(OUT) && !exists(TMP);
      }
      if (!good && !bad) snprintf(why, sizeof why, "old=%d n=%ld st=%d tmp=%d out=%d", with_old, n, (int)st, exists(TMP), exists(OUT));
      if (!good) bad++;
      (void)start;
    }
  }
  check("swap_fail_keeps_tmp", bad == 0 && nswap > 0, why[0] ? why : "no FU_SWAP outcome was produced");
  check("swap_text_honest", strlen(FUSE_SWAP_LINE1) <= 25 && strlen(FUSE_SWAP_LINE2) <= 25 &&
        strlen(FUSE_SWAP_LINE3) <= 25 && strlen(FUSE_SWAP_LINE4) <= 25 &&
        !strstr(FUSE_SWAP_LINE1 FUSE_SWAP_LINE2 FUSE_SWAP_LINE3 FUSE_SWAP_LINE4, "changed") &&
        strstr(FUSE_SWAP_LINE2, "fuse.tmp") != NULL, "FU_SWAP text claims nothing changed or hides the tmp name");
  (void)nok;
}

/* m1: a garbage-torn FAT sector in the swap's tail must never free a bystander's clusters or leak
 * the image. A rerun may finish (FU_OK), refuse (FU_SHARED_CHAIN: run chkdsk) or hit an unreadable
 * directory (FU_IO: nothing is deleted); it never changes /saves/a.sav. */
static void t_garbage_tail(int k) {
  static uint8_t sav[65536];
  FuseResult r; FuStatus st2; unsigned long cnt; long cut, lo; int bad = 0, tries = 0;
  uint32_t len, want_crc; DWORD base; char why[120] = "";
  for (cut = 0; cut < (long)sizeof sav; cut++) sav[cut] = (uint8_t)(cut * 31u + 5u);
  want_crc = crc32_update(0, sav, sizeof sav);
  if (!mk_card(k)) return;
  if (f_mkdir("/saves") != FR_OK || !put_file("/saves/a.sav", sav, sizeof sav)) { report("garbage_cut_setup", k, "setup"); return; }
  if (run(&r) != FU_OK) { report("garbage_cut_setup", k, "first run"); return; }
  rd_snapshot();
  g_th = h_count; g_phase_n = 0;
  (void)run(&r); clear_hooks();
  cnt = g_wlast - g_w0;
  lo = (long)cnt - 16;
  if (lo < 0) lo = 0;
  rd_restore();
  if (!remount()) { report("garbage_cut_setup", k, "remount"); return; }
  base = free_scan();
  for (cut = lo; cut <= (long)cnt + 1; cut++) {
    DWORD left; bool ok;
    rd_restore();
    if (!remount()) { report("garbage_cut_setup", k, "remount"); return; }
    rd_cut_garbage = 1; rd_cut_torn = 0;
    g_cut_k = cut; g_th = h_cut;
    (void)run(&r); clear_hooks();
    rd_cut_garbage = 0;
    remount();
    st2 = run(&r);
    tries++;
    left = free_scan();
    ok = (st2 == FU_OK || st2 == FU_SHARED_CHAIN || st2 == FU_IO) &&
         file_crc("/saves/a.sav", &len) == want_crc && len == sizeof sav;   /* leaks are m4's, documented */
    if (!ok && !bad) snprintf(why, sizeof why, "cut %ld of %lu: rerun st=%d, free %u -> %u", cut, cnt, (int)st2, (unsigned)base, (unsigned)left);
    if (!ok) bad++;
  }
  rd_cut_garbage = 0;
  check("garbage_cut_tail", bad == 0 && tries > 12, why[0] ? why : "no cuts tried");
}

/* m1, deterministic (FAT32): a stale tmp whose chain wanders into another file's clusters is not
 * unlinked (that would free the bystander); the run says FU_SHARED_CHAIN and changes nothing. */
static void t_stale_chain(int k) {
  static uint8_t sav[65536];
  FuseResult r; FuStatus st; FIL f; DWORD tcl, scl, mid, e; uint32_t len, i, want_crc; DWORD before;
  unsigned char* sec;
  if (k != 0) return;   /* FAT32 only by design */
  for (i = 0; i < sizeof sav; i++) sav[i] = (uint8_t)(i * 13u + 1u);
  want_crc = crc32_update(0, sav, sizeof sav);
  if (!mk_card(k) || !put_file("/saves.sav", sav, sizeof sav) || !big_file(TMP, g_plan.total, 0)) { report("stale_chain_setup", k, "setup"); return; }
  if (f_open(&f, "/saves.sav", FA_READ) != FR_OK) { report("stale_chain_setup", k, "setup failed"); return; }
  scl = f.obj.sclust; (void)f_close(&f);
  if (f_open(&f, TMP, FA_READ) != FR_OK) { report("stale_chain_setup", k, "setup failed"); return; }
  tcl = f.obj.sclust; (void)f_close(&f);
  mid = tcl + 1000u;
  sec = rd_sector(g_fs.fatbase + (mid * 4u) / 512u);
  if (!sec) { report("stale_chain_setup", k, "no FAT sector"); return; }
  e = scl; for (i = 0; i < 4; i++) sec[(mid * 4u) % 512u + i] = (uint8_t)(e >> (8 * i));
  if (!remount()) { report("stale_chain_setup", k, "remount"); return; }
  before = free_scan();
  st = run(&r);
  check("stale_chain_refused", st == FU_SHARED_CHAIN && exists(TMP) && !exists(OUT) && free_scan() == before &&
        file_crc("/saves.sav", &len) == want_crc && len == sizeof sav, "a torn stale chain was followed or the run went on");
}

/* R1: a clean cut inside step 2's allocation (alloc_by_seek on a fragmented card) leaves tmp with a
 * chain longer than its size. The rerun must unlink it and finish, not refuse FU_SHARED_CHAIN. */
static void t_stale_alloc_cut(int k) {
  FuseResult r; FuStatus st; unsigned long w; long c; int bad = 0, tries = 0; char why[100] = "";
  if (!mk_card(k)) return;
  /* 3x the image in 120 holes (slack for the clusters a cut strands on exFAT), none holds the image */
  if (!frag_layout_x(120, 3u)) { report("stale_alloc_cut_setup", k, "could not build the fragment layout"); return; }
  rd_snapshot();
  w = rd_writes;
  g_th = h_count; g_phase_n = 0;
  st = run(&r); clear_hooks();
  if (st != FU_OK || r.runs < 2u) { report("stale_alloc_cut_setup", k, "uncut run on the fragmented card failed or was contiguous"); return; }
  w = g_w0 - w;                                   /* sectors written before tick 0: the allocation */
  for (c = 1; c <= (long)w + 1; c += 4) {
    rd_restore();
    if (!remount()) { report("stale_alloc_cut_setup", k, "remount"); return; }
    rd_cut_sectors = c;
    (void)run(&r);
    remount();
    st = run(&r);
    tries++;
    if (!(st == FU_OK && file_is_image(OUT) && !exists(TMP)) && !bad) snprintf(why, sizeof why, "cut %ld of %lu: rerun st=%d", c, w, (int)st);
    if (!(st == FU_OK && file_is_image(OUT) && !exists(TMP))) bad++;
  }
  check("stale_alloc_cut_rerun", bad == 0 && tries > 8, why[0] ? why : "too few cuts tried");
}

/* R2: a stale tmp whose chain loops back into itself must be refused, not walked forever. A hang is
 * a FAIL: SIGALRM prints it and exits non-zero instead of stalling the gate. */
static void on_alarm(int sig) {
  static const char m[] = "CASE stale_cycle_refused_fat32 FAIL: hang (SIGALRM)\nCASES 0/0\n";
  (void)sig;
  (void)!write(1, m, sizeof m - 1);
  _exit(3);
}
static void t_stale_cycle(int k) {
  FuseResult r; FuStatus st; FIL f; DWORD tcl, mid; unsigned char* sec; uint32_t i;
  if (k != 0) return;   /* FAT32 only by design */
  if (!mk_card(k) || !big_file(TMP, g_plan.total, 0)) { report("stale_cycle_setup", k, "setup"); return; }
  if (f_open(&f, TMP, FA_READ) != FR_OK) { report("stale_cycle_setup", k, "open tmp"); return; }
  tcl = f.obj.sclust; (void)f_close(&f);
  mid = tcl + 1000u;
  sec = rd_sector(g_fs.fatbase + (mid * 4u) / 512u);
  if (!sec) { report("stale_cycle_setup", k, "no FAT sector"); return; }
  for (i = 0; i < 4; i++) sec[(mid * 4u) % 512u + i] = (uint8_t)((tcl + 10u) >> (8 * i));   /* back into the chain */
  if (!remount()) { report("stale_cycle_setup", k, "remount"); return; }
  signal(SIGALRM, on_alarm);
  alarm(30);
  st = run(&r);
  alarm(0);
  check("stale_cycle_refused", st == FU_SHARED_CHAIN && exists(TMP) && !exists(OUT), "a looping stale chain was not refused");
}

/* m3: a byte of out corrupted after the swap is caught by the 1-MiB samples. */
static void t_sample_flip(int k) {
  FuseResult r; FuStatus st;
  if (!mk_card(k)) return;
  g_reopen_hook = rh_flip; st = run(&r); clear_hooks();
  check("sample_flip", st == FU_UNVERIFIED && r.why == UV_SAMPLE && r.fail_at == 5u * 1048576u && exists(OUT),
        "want UV_SAMPLE at 5 MiB with out kept");
}

/* m4: cuts inside f_expand and inside step 6's unlink. Never neither; the rerun finishes. The
 * stranded clusters are recorded (INFO lines), not asserted: only chkdsk can reclaim them. */
static void t_expand_cut(int k) {
  static const long cuts[3] = { 1, 2, 8 };
  int c, with_old;
  for (with_old = 0; with_old < 2; with_old++) {
    for (c = 0; c < 3; c++) {
      FuseResult r; FuStatus st; DWORD base, left; char nm[40]; bool neither, again;
      if (!mk_card(k)) return;
      if (with_old && run(&r) != FU_OK) { report("expand_cut_setup", k, "setup"); return; }
      base = free_scan();
      rd_cut_sectors = cuts[c];
      (void)run(&r);
      remount();
      neither = with_old && !file_is_image(OUT);
      st = run(&r);
      again = st == FU_OK && file_is_image(OUT) && !exists(TMP);
      left = free_scan();
      printf("INFO expand_cut old=%d cut=%ld %s: stranded %d clusters\n", with_old, cuts[c], KN[k], (int)base - (int)left - (with_old ? 0 : (int)((g_plan.total + (uint32_t)g_fs.csize * 512u - 1u) / ((uint32_t)g_fs.csize * 512u))));
      snprintf(nm, sizeof nm, "expand_cut_%s_%ld", with_old ? "old" : "fresh", cuts[c]);
      check(nm, !neither && again, "old output lost, or the rerun did not finish");
    }
  }
}

static void t_unlink_cut_old(int k) {
  FuseResult r; FuStatus st; unsigned long cnt; long cut; int bad = 0, tries = 0; char why[100] = "";
  if (!mk_card(k)) return;
  if (run(&r) != FU_OK) { report("unlink_cut_setup", k, "setup"); return; }
  rd_snapshot();
  g_th = h_count; g_phase_n = 0;
  (void)run(&r); clear_hooks();
  cnt = g_wlast - g_w0;
  for (cut = (long)cnt - 8; cut <= (long)cnt + 1; cut++) {
    bool alive;
    rd_restore();
    if (!remount()) { report("unlink_cut_setup", k, "remount"); return; }
    g_cut_k = cut; g_th = h_cut;
    (void)run(&r); clear_hooks();
    remount();
    alive = file_is_image(OUT) || file_is_image(TMP);       /* old or new output, or the verified tmp */
    st = run(&r);
    tries++;
    if (!(alive && st == FU_OK && file_is_image(OUT)) && !bad) snprintf(why, sizeof why, "cut %ld of %lu: alive=%d rerun=%d", cut, cnt, alive, (int)st);
    if (!(alive && st == FU_OK && file_is_image(OUT))) bad++;
  }
  check("unlink_cut_old", bad == 0 && tries > 8, why[0] ? why : "no cuts tried");
}

/* m5 + m6 */
static void t_job_guards(int k) {
  FuseResult r; FuStatus st; FuseJob j; unsigned long w; uint32_t len; int i; bool ok = true;
  if (!mk_card(k)) return;
  j = mk_job(); j.pat = NULL;
  st = run_job(&j, &r);
  check("pat_null_not_cleared", st == FU_OK && !r.pat_cleared && file_is_image(OUT), "a NULL pat path must not report cleared");
  if (!mk_card(k) || !put_file(APP_PATH, g_app, APP_LEN)) { report("job_guards_setup", k, "setup failed"); return; }
  w = rd_writes;
  for (i = 0; i < 6; i++) {
    j = mk_job();
    if (i == 0) j.tmp = OUT;
    else if (i == 1) j.tmp = APP_PATH;
    else if (i == 2) j.tmp = "/POKELINKSIM/PokeLinkSim.GBA";        /* case-blind alias of out */
    else if (i == 3) j.pat = OUT;
    else if (i == 4) j.pat = APP_PATH;
    else j.pat = TMP;
    st = run_job(&j, &r);
    if (st != FU_PLAN || rd_writes != w) ok = false;
  }
  check("job_alias_refused", ok && file_crc(APP_PATH, &len) == crc32_update(0, g_app, APP_LEN) && len == APP_LEN && !exists(OUT),
        "an aliasing job was run or wrote to the card");
}

static void t_reopen_family(int k) {
  FuseResult r; FuStatus st;
  if (!mk_card(k)) return;
  g_th = h_readfail; st = run(&r); clear_hooks();
  check("sample_read_fail", st == FU_UNVERIFIED && r.why == UV_SAMPLE && file_is_image(OUT), "want UV_SAMPLE with out kept");
  if (!mk_card(k)) return;
  g_reopen_hook = rh_fail; st = run(&r); clear_hooks();
  check("reopen_failed", st == FU_UNVERIFIED && r.why == UV_REOPEN && file_is_image(OUT), "want UV_REOPEN with out kept");
  if (!mk_card(k)) return;
  g_reopen_hook = rh_tmp; st = run(&r); clear_hooks();
  check("tmp_recreated", st == FU_UNVERIFIED && r.why == UV_TMP_LEFT && exists(TMP) && exists(OUT), "want UV_TMP_LEFT, both kept");
  if (!mk_card(k)) return;
  g_reopen_hook = rh_trunc; st = run(&r); clear_hooks();
  check("out_truncated", st == FU_UNVERIFIED && r.why == UV_SIZE, "want UV_SIZE");
}

/* tmp and out on one chain: a cross-folder rename cut between its two directory writes. */
static bool build_shared(void) {
  FuseResult r; int cut;
  FuseJob j = mk_job();
  j.out = "/gba/PokeLinkSim.gba";
  if (run_job(&j, &r) != FU_OK) return false;
  rd_snapshot();
  for (cut = 0; cut < 8; cut++) {
    FIL a, b; DWORD sa, sb;
    rd_restore();
    rd_cut_sectors = cut;
    (void)f_rename("/gba/PokeLinkSim.gba", TMP);
    if (!remount()) return false;
    if (f_open(&a, TMP, FA_READ) == FR_OK) {
      sa = a.obj.sclust; f_close(&a);
      if (f_open(&b, "/gba/PokeLinkSim.gba", FA_READ) == FR_OK) {
        sb = b.obj.sclust; f_close(&b);
        if (sa != 0 && sa == sb) return true;
      }
    }
  }
  return false;
}

static void t_shared(int k) {
  FuseResult r; FuStatus st; DWORD before; FuseJob j;
  FIL f;
  if (!mk_card(k)) return;
  if (!build_shared()) { report("shared_chain_setup", k, "could not tear a rename between its two writes"); return; }
  j = mk_job(); j.out = "/gba/PokeLinkSim.gba";
  before = free_scan();
  st = run_job(&j, &r);
  check("shared_chain_refused", st == FU_SHARED_CHAIN && exists(TMP) && exists("/gba/PokeLinkSim.gba") && free_scan() == before,
        "want FU_SHARED_CHAIN with both entries and the free count untouched");
  check("shared_chain_direct", fuse_sd_shared_chain((FIL*)(void*)g_scr, TMP, "/gba/PokeLinkSim.gba") == FU_SHARED_CHAIN, "direct call");
  /* two empty files: sclust 0 on both, not a shared chain */
  if (!mk_card(k)) return;
  if (!put_file(TMP, 0, 0) || !put_file(OUT, 0, 0)) { report("two_empty_setup", k, "setup"); return; }
  check("two_empty_not_shared", fuse_sd_shared_chain(&f, TMP, OUT) == FU_OK, "two 0 B files are not a shared chain");
  check("two_empty_out_kept_by_guard", run(&r) == FU_OUT_KEEP && exists(OUT) && exists(TMP),
        "rev 4: a 0 B out is not fused-shaped, step 0 refuses before step 1");
  /* empty tmp + fused-shaped out: the run succeeds */
  if (!mk_card(k)) return;
  (void)run(&r);
  if (!put_file(TMP, 0, 0)) { report("empty_tmp_setup", k, "setup"); return; }
  check("empty_tmp_fused_out_ok", run(&r) == FU_OK && file_is_image(OUT) && !exists(TMP), "empty tmp must be replaced");
}

static void t_scratch_rom(int k) {
  FuseResult r; FuStatus st; FuseJob j; unsigned long w;
  if (!mk_card(k)) return;
  j = mk_job(); j.scratch = (uint8_t*)(uintptr_t)0x08000000u;
  w = rd_writes;
  st = run_job(&j, &r);
  check("scratch_in_rom_refused", st == FU_PLAN && rd_writes == w && !exists(TMP), "a ROM-window scratch must be refused before any write");
  j = mk_job(); j.scratch = g_scr + 2;
  st = run_job(&j, &r);
  check("scratch_misaligned_refused", st == FU_PLAN && rd_writes == w, "a misaligned scratch must be refused");
}

static bool mk_pat(bool with_dir) {
  FIL f; (void)f;
  if (with_dir && f_mkdir("/PATCH") != FR_OK) return false;
  return !with_dir || (put_file(PAT, (const uint8_t*)"p", 1) && put_file("/PATCH/PokeLinkSim-artless.pat", (const uint8_t*)"a", 1) &&
                       put_file("/PATCH/other.pat", (const uint8_t*)"o", 1));
}

static void t_pat(int k) {
  FuseResult r; FuStatus st;
  if (!mk_card(k) || !mk_pat(true)) { report("pat_setup", k, "setup failed"); return; }
  st = run(&r);
  check("pat_cleared", st == FU_OK && r.pat_cleared && !exists(PAT), "the add-on cache entry must be gone after FU_OK");
  check("pat_others_untouched", exists("/PATCH/PokeLinkSim-artless.pat") && exists("/PATCH/other.pat"), "another .pat was touched");
  if (!mk_card(k)) return;
  st = run(&r);
  check("pat_no_dir", st == FU_OK && r.pat_cleared, "no /PATCH folder is still cleared");
  if (!mk_card(k) || !mk_pat(true)) { report("pat_setup", k, "setup failed"); return; }
  g_th = h_lie2; st = run(&r); clear_hooks(); remount();
  check("pat_kept_on_verify_fail", st == FU_VERIFY && exists(PAT) && !r.pat_cleared, "a failed run must leave /PATCH alone");
  if (!mk_card(k)) return;
  if (!mk_pat(true)) { report("pat_setup", k, "setup failed"); return; }
  g_th = h_lie_after_check; st = run(&r); clear_hooks(); remount();
  check("pat_kept_on_unverified", st == FU_UNVERIFIED && exists(PAT) && !r.pat_cleared, "an unverified run must leave /PATCH alone");
}

/* ---- rev 4: locate + out guard ------------------------------------------------------------------- */

static FuseApp mk_app_desc(void) {
  FuseApp a;
  a.app_len = APP_LEN; a.app_crc = g_app_crc; a.rec_off = REC_OFF; a.scratch = g_loc; a.scratch_len = FUSE_LOC_SCRATCH;
  return a;
}

static bool put_hint(const char* text) { return (f_mkdir("/SAVER") == FR_OK || exists("/SAVER")) && put_file("/SAVER/Recently play.txt", (const uint8_t*)text, (uint32_t)strlen(text)); }

static void t_hints(int k) {
  FuseApp a = mk_app_desc(); char path[256]; FuStatus st; uint8_t* alt; unsigned long r0;
  char longline[400];
  if (!mk_card(k)) return;
  put_file(APP_PATH, g_app, APP_LEN);
  put_hint("/gba/PokeLinkSim-artless.gba\n/gba/older.gba\n/gba/oldest.gba\n");
  st = fuse_sd_find_hint(&a, path);
  check("hint_ok", st == FU_OK && strcmp(path, APP_PATH) == 0, "first line must be found");
  put_hint("/gba/PokeLinkSim-artless.gba   \r\n/gba/older.gba\r\n");
  st = fuse_sd_find_hint(&a, path);
  check("hint_crlf_spaces", st == FU_OK && strcmp(path, APP_PATH) == 0, "CRLF and trailing spaces must trim");
  put_hint("/gba/Other.gba\n");
  big_file("/gba/Other.gba", 20u * 1024u * 1024u, 0);
  r0 = rd_reads;
  st = fuse_sd_find_hint(&a, path);
  check("hint_points_elsewhere", st == FU_NOT_FOUND && rd_reads - r0 < 64u && path[0] == 0, "size mismatch must stop at the directory entry");
  f_unlink("/SAVER/Recently play.txt"); f_unlink("/SAVER");
  st = fuse_sd_find_hint(&a, path);
  check("hint_missing_file", st == FU_NOT_FOUND, "a missing hint file is FU_NOT_FOUND, never FU_IO");
  alt = malloc(APP_LEN); memcpy(alt, g_app, APP_LEN);
  alt[0x4000] ^= 1;
  put_file(APP_PATH, alt, APP_LEN); put_hint("/gba/PokeLinkSim-artless.gba\n");
  check("hint_crc_mismatch", fuse_sd_find_hint(&a, path) == FU_NOT_FOUND, "one flipped byte must fail the CRC proof");
  memcpy(alt, g_app, APP_LEN);
  put32(alt + REC_OFF + 8, 0x00400000u); put32(alt + REC_OFF + 12, 0x01000000u); alt[REC_OFF + 15] = 0x55; alt[REC_OFF + 19] = 0x66;
  put_file(APP_PATH, alt, APP_LEN);
  check("hint_record_bytes_ignored", fuse_sd_find_hint(&a, path) == FU_OK, "the 16 bytes after the magic are outside the CRC");
  free(alt);
  put_file(APP_PATH, g_app, APP_LEN);
  longline[0] = '/'; memset(longline + 1, 'a', 298); longline[299] = '\n'; longline[300] = 0;
  put_hint(longline);
  check("hint_too_long", fuse_sd_find_hint(&a, path) == FU_NOT_FOUND, "a >= 256 B line must be refused");
  check("is_app_direct", fuse_sd_is_app(&a, APP_PATH) && !fuse_sd_is_app(&a, "/gba/nothere.gba"), "is_app yes/no");
}

static void listing(char* out, size_t cap) {
  static const char* dirs[3] = { "/", "/gba", APP_DIR };
  int d; out[0] = 0;
  for (d = 0; d < 3; d++) {
    DIR dir; FILINFO fi;
    if (f_opendir(&dir, dirs[d]) != FR_OK) continue;
    while (f_readdir(&dir, &fi) == FR_OK && fi.fname[0]) {
      char one[300]; snprintf(one, sizeof one, "%s/%s:%lu;", dirs[d], fi.fname, (unsigned long)fi.fsize);
      if (strlen(out) + strlen(one) + 1 < cap) strcat(out, one);
    }
    f_closedir(&dir);
  }
}

static void t_outguard(int k) {
  FuseResult r; FuStatus st; FuseJob j; DWORD fs0; bool ex = false;
  char l0[4096], l1[4096]; uint8_t hdr[0xC0]; uint32_t len, crc0;
  if (!mk_card(k)) return;
  /* the running file is already named PokeLinkSim.gba */
  put_file("/gba/PokeLinkSim.gba", g_app, APP_LEN);
  j = mk_job(); j.app_path = "/gba/PokeLinkSim.gba"; j.out = "/GBA/pokelinksim.gba";
  fs0 = free_scan(); listing(l0, sizeof l0); rd_snapshot();
  st = run_job(&j, &r); listing(l1, sizeof l1);
  check("out_is_app", st == FU_OUT_KEEP && free_scan() == fs0 && strcmp(l0, l1) == 0 && rd_changed(g_chg, SECTORS) == 0u &&
        !fuse_sd_out_ok("/GBA/pokelinksim.gba", "/gba/PokeLinkSim.gba", &ex) && ex, "writing over the running file");
  /* an artless image as out */
  if (!mk_card(k)) return;
  put_file(OUT, g_app, APP_LEN);
  st = run(&r);
  crc0 = file_crc(OUT, &len);
  check("out_artless_kept", st == FU_OUT_KEEP && len == APP_LEN && crc0 == crc32_update(0, g_app, APP_LEN) && !exists(TMP),
        "an artless file named PokeLinkSim.gba was replaced");
  /* a foreign 20 MiB file */
  if (!mk_card(k)) return;
  mk_hdr(hdr, "OTHERGAME", "ZZZZ", 0, 0x96);
  big_file(OUT, 20u * 1024u * 1024u, hdr);
  st = run(&r);
  check("out_foreign_kept", st == FU_OUT_KEEP && !exists(TMP) && !fuse_sd_out_ok(OUT, APP_PATH, &ex) && ex, "a foreign file was replaced");
  /* an earlier fused-shaped output */
  if (!mk_card(k)) return;
  memcpy(hdr, g_expect, 0xC0);
  big_file(OUT, 17u * 1024u * 1024u, hdr);
  check("out_ok_fused_shaped", fuse_sd_out_ok(OUT, APP_PATH, &ex) && ex, "fused-shaped out must pass the guard");
  st = run(&r);
  check("out_fused_replaced", st == FU_OK && file_is_image(OUT) && !exists(TMP), "an earlier fused copy must be replaced");
  /* tmp in the app folder, out in the card folder */
  if (!mk_card(k)) return;
  j = mk_job(); j.out = "/gba/PokeLinkSim.gba";
  st = run_job(&j, &r);
  check("out_other_folder", st == FU_OK && file_is_image("/gba/PokeLinkSim.gba") && !exists(TMP) && !exists(OUT), "rename across folders");
  check("out_ok_absent", fuse_sd_out_ok("/gba/NoSuch.gba", APP_PATH, &ex) && !ex, "absent out is fine and reported absent");
}

/* M2: a folder named PokeLinkSim.gba is never replaced, empty or not, and nothing big is written. */
static void t_outdir(int k) {
  int full; bool ex = false;
  for (full = 0; full < 2; full++) {
    FuseResult r; FuStatus st; char nm[40]; unsigned long w; DWORD fs0; char l0[4096], l1[4096];
    if (!mk_card(k)) return;
    if (f_mkdir(OUT) != FR_OK || (full && !put_file(OUT "/keep.txt", (const uint8_t*)"mine", 4))) {
      report("out_dir_setup", k, "setup"); return;
    }
    fs0 = free_scan(); listing(l0, sizeof l0); rd_snapshot(); w = rd_writes;
    st = run(&r); listing(l1, sizeof l1);
    snprintf(nm, sizeof nm, full ? "out_is_dir_kept_full" : "out_is_dir_kept_empty");
    {
      FILINFO fi; bool dir = f_stat(OUT, &fi) == FR_OK && (fi.fattrib & AM_DIR);
      bool keep = !full || exists(OUT "/keep.txt");
      check(nm, st == FU_OUT_KEEP && dir && keep && !exists(TMP) && rd_writes == w && rd_changed(g_chg, SECTORS) == 0u &&
            free_scan() == fs0 && strcmp(l0, l1) == 0 && !fuse_sd_out_ok(OUT, APP_PATH, &ex) && ex,
            "a folder named like the output was replaced, or 17 MiB was written");
    }
  }
}

static void t_free(int k) {
  uint32_t kib = 0;
  if (!mk_card(k)) return;
  check("free_ok", fuse_sd_free(&g_fs, g_plan.total, &kib) == FU_OK && kib > 30u * 1024u, "a fresh 64 MiB card holds the image");
  if (!fill_card_to(8u * 1024u * 1024u)) { report("free_setup", k, "setup failed"); return; }
  check("free_short", fuse_sd_free(&g_fs, g_plan.total, &kib) == FU_NO_SPACE && kib >= 7u * 1024u && kib <= 9u * 1024u, "8 MiB free is short");
}

int main(void) {
  int k;
  setvbuf(stdout, NULL, _IOLBF, 0);   /* N3: a SIGALRM _exit keeps every line before the hang */
  mk_inputs();
  for (k = 0; k < 2; k++) {
    clear_hooks();
    t_happy(k); t_io_fail(k); t_lie(k); t_balance(k); t_full(k); t_frag(k); t_cancel(k);
    t_magic(k); t_swallowed(k); t_swap_fail(k); t_garbage_tail(k); t_stale_chain(k); t_stale_alloc_cut(k); t_stale_cycle(k); t_sample_flip(k); t_expand_cut(k); t_unlink_cut_old(k); t_job_guards(k); t_reopen_family(k); t_shared(k); t_scratch_rom(k); t_pat(k);
    t_hints(k); t_outguard(k); t_outdir(k); t_free(k);
  }
  printf("CASES %d/%d\n", g_pass, g_total);
  return g_fail ? 1 : 0;
}
