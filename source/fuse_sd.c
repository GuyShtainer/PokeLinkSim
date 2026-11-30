/* NEW (pls-902, F3a). The FatFs engine of the on-cart fuser; see fuse_sd.h and
 * docs/plans/fuse-users-rom.md section 2. FatFs + fuse_core only (host-testable).
 *
 * Rules this file keeps (plan 1f): every byte given to the write call is in the caller's scratch,
 * copied there in normal mode between FatFs calls; wr() is the ONLY write call and refuses a
 * source in the ROM window (0x08000000..0x0DFFFFFF). The game ROM is read through the
 * caller's RomReadFn, never opened for write. No recursion, no goto, every loop bounded by
 * the image size (<= 20 MiB / 32 KiB chunks). */
#include <string.h>
#include "fuse_sd.h"

#define ROM_WIN_LO   0x08000000u
#define ROM_WIN_HI   0x0DFFFFFFu
#define MIB          0x00100000u
#define MAX_RUNS     60u
#define MAP_DWORDS   128u
#define HDR_TITLE    0xA0u
#define SAMPLE_SPAN  512u
#define MAX_SAMPLES  32u

/* scratch layout of fuse_sd_run */
#define OFF_A        0u
#define OFF_B        FUSE_CHUNK
#define OFF_MAP      (2u * FUSE_CHUNK)
#define OFF_FIL      (OFF_MAP + 512u)
#define OFF_DIR      (OFF_FIL + 704u)
/* scratch layout of the locate calls */
#define LOC_OFF_FIL  FUSE_CHUNK
#define LOC_OFF_LINE (FUSE_CHUNK + 704u)
#define LINE_BYTES   512u
#define PATH_BYTES   256u

static const char k_hint_path[] = "/SAVER/Recently play.txt";
static const uint8_t k_app_title[12] = { 'P','o','k','e','L','i','n','k','S','i','m', 0 };

typedef struct {
  const FuseJob* j; FuseResult* r;
  uint8_t* a; uint8_t* b; DWORD* map; FIL* fp; char* dir;
  uint8_t magic[8];
} Ctx;

/* ---- small helpers ---------------------------------------------------------- */

static bool in_rom_window(const void* p, uint32_t len) {
  uintptr_t lo = (uintptr_t)p;
  uintptr_t hi = lo + (len ? len - 1u : 0u);
  return (lo >= ROM_WIN_LO && lo <= ROM_WIN_HI) || (hi >= ROM_WIN_LO && hi <= ROM_WIN_HI);
}

static bool scratch_ok(const uint8_t* s, uint32_t have, uint32_t need) {
  return s != 0 && (((uintptr_t)s) & 3u) == 0u && have >= need && !in_rom_window(s, need);
}

static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

/* FAT is case-blind: compare the way the card does (ASCII fold). */
static bool names_equal(const char* x, const char* y) {
  uint32_t i;
  for (i = 0; i < 4096u; i++) {
    if (lower(x[i]) != lower(y[i])) return false;
    if (x[i] == 0) return true;
  }
  return false;
}

static bool missing(FRESULT fr) { return fr == FR_NO_FILE || fr == FR_NO_PATH; }

/* The ONE write. A ROM-resident source would write the bootloader and report success
 * (docs/kb/gotchas-and-techniques.md section 6): refuse it. */
static bool wr(FIL* fp, const void* src, uint32_t n) {
  UINT bw = 0;
  if (!fp || !src || n == 0u || in_rom_window(src, n)) return false;
  return f_write(fp, src, n, &bw) == FR_OK && bw == n;
}

static bool rd(FIL* fp, void* dst, uint32_t n) {
  UINT br = 0;
  return f_read(fp, dst, n, &br) == FR_OK && br == n;
}

static void put_result(FuseResult* r, FuStatus st) { r->st = st; }

/* ---- free space ---------------------------------------------------------------- */

FuStatus fuse_sd_free(FATFS* fs, uint32_t need, uint32_t* free_kib) {
  DWORD nclst = 0;
  FATFS* pf = 0;
  uint64_t csz, bytes, kib;
  if (!fs || !free_kib) return FU_PLAN;
  *free_kib = 0u;
  if (f_getfree("", &nclst, &pf) != FR_OK || pf != fs) return FU_IO;
  csz = (uint64_t)pf->csize * FF_MAX_SS;
  bytes = (uint64_t)nclst * csz;
  kib = bytes / 1024u;
  *free_kib = kib > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)kib;
  return bytes >= (uint64_t)need + 2u * csz ? FU_OK : FU_NO_SPACE;
}

/* ---- the output guard (step 0, rev 4) --------------------------------------------- */

/* Does the open file look like a fused PokeLinkSim: size in (16 MiB, 20 MiB], title at 0xA0? */
static bool fused_shaped(FIL* fp) {
  uint8_t title[12];
  FSIZE_t sz = f_size(fp);
  return sz > FUSE_ROM_BYTES && sz <= FUSE_LIMIT && f_lseek(fp, HDR_TITLE) == FR_OK &&
         rd(fp, title, sizeof title) && memcmp(title, k_app_title, sizeof title) == 0;
}

/* FU_OK: out may be written (absent, or an earlier fused copy). FU_OUT_KEEP: it is the
 * running file or something else that is not a fused PokeLinkSim. FU_IO: card error. */
static FuStatus out_check(FIL* fp, const char* out, const char* app_path, bool* exists) {
  FILINFO fi;
  FRESULT fr = f_stat(out, &fi);
  FuStatus st = FU_OK;
  *exists = false;
  /* a folder named like the output: f_open reports FR_NO_FILE for it, so it would pass as absent
   * and step 6 would delete an empty one (M2). It is somebody's folder: keep it. */
  if (fr == FR_OK && (fi.fattrib & AM_DIR)) { *exists = true; return FU_OUT_KEEP; }
  if (fr != FR_OK && !missing(fr)) return FU_IO;
  fr = f_open(fp, out, FA_READ);
  *exists = (fr == FR_OK);
  if (fr != FR_OK && !missing(fr)) return FU_IO;
  if (names_equal(out, app_path)) st = FU_OUT_KEEP;
  else if (*exists && !fused_shaped(fp)) st = FU_OUT_KEEP;
#ifdef FUSE_TEST_SKIP_OUT_GUARD   /* planted-red build: the guard says yes to everything */
  st = FU_OK;
#endif
  if (*exists) (void)f_close(fp);
  return st;
}

bool fuse_sd_out_ok(const char* out, const char* app_path, bool* exists) {
  FIL fil;
  bool ex = false;
  FuStatus st;
  if (!out || !app_path) { if (exists) *exists = false; return false; }
  st = out_check(&fil, out, app_path, &ex);
  if (exists) *exists = ex;
  return st == FU_OK;
}

/* ---- shared chain (step 1) ----------------------------------------------------------- */

FuStatus fuse_sd_shared_chain(FIL* fp, const char* tmp, const char* out) {
  DWORD a = 0, b = 0;
  FRESULT fr = f_open(fp, tmp, FA_READ);
  if (fr == FR_OK) { a = fp->obj.sclust; (void)f_close(fp); }
  else return missing(fr) ? FU_OK : FU_IO;
  fr = f_open(fp, out, FA_READ);
  if (fr == FR_OK) { b = fp->obj.sclust; (void)f_close(fp); }
  else return missing(fr) ? FU_OK : FU_IO;
  return (a != 0u && a == b) ? FU_SHARED_CHAIN : FU_OK;
}

/* ---- image generation (shared by the write pass, the check pass and the samples) ------ */

/* Fill buf with image bytes [pos, pos+n), n <= max, from one region. Scans ROM bytes for the
 * magic when `scan` is given (the write pass). */
static FuStatus gen(const Ctx* c, uint32_t pos, uint32_t max, uint8_t* buf, FuseScan* scan,
                    uint32_t* n_out) {
  FuseSrc src;
  uint32_t soff = 0u, n = fuse_span(c->j->plan, pos, max, &src, &soff);
  if (n == 0u) return FU_PLAN;
  if (src == FS_APP) {
    if (!c->j->app(soff, buf, n)) return FU_IO;
  } else if (src == FS_ROM) {
    if (!c->j->rom(c->j->rom_ctx, soff, buf, n)) return FU_IO;
    if (scan && fuse_scan(scan, c->magic, buf, n)) return FU_MAGIC_IN_ROM;
  } else {
    memset(buf, 0xFF, n);
  }
  fuse_patch(c->j->plan, pos, buf, n);
  *n_out = n;
  return FU_OK;
}

static bool tick(const Ctx* c, int ph, uint32_t done, uint32_t total) {
  return c->j->tick == 0 || c->j->tick(ph, done, total, c->j->tick_ctx);
}

/* ---- job validation -------------------------------------------------------------------- */

static bool job_ok(const FuseJob* j) {
  const FusePlan* p;
  if (!j || !j->plan || !j->app || !j->rom || !j->fs || !j->reopen) return false;
  if (!j->app_path || !j->tmp || !j->out) return false;     /* tick and pat may be NULL */
  /* m6: tmp is unlinked by step 1 and replaced by step 6; pat is unlinked by step 8. None may be
   * the running app or the output (FAT is case-blind, so compare the way the card does). */
  if (names_equal(j->tmp, j->out) || names_equal(j->tmp, j->app_path)) return false;
  if (j->pat && (names_equal(j->pat, j->out) || names_equal(j->pat, j->app_path) || names_equal(j->pat, j->tmp))) return false;
  p = j->plan;
  if (p->rom_len != FUSE_ROM_BYTES || p->total > FUSE_LIMIT) return false;
  if (p->rom_off < p->app_len || p->rom_off % FUSE_ALIGN != 0u) return false;
  if (p->total != p->rom_off + p->rom_len + FUSE_TAIL) return false;
  /* N2: R1's stale-tmp shortcut assumes every allocation step but the last leaves the tmp at
   * <= FUSE_ROM_BYTES, i.e. app + tail fit in the final 1 MiB step. Refuse a larger app. */
  if (p->rom_off + FUSE_TAIL > MIB) return false;
  if (p->rec_off + FUSE_REC_BYTES > p->app_len) return false;
  return scratch_ok(j->scratch, j->scratch_len, FUSE_RUN_SCRATCH);
}

/* ---- steps 1-2: stale tmp, allocation ---------------------------------------------------- */

static FuStatus dir_of_tmp(Ctx* c) {
  const char* t = c->j->tmp;
  uint32_t i, last = 0u, n = 0u;
  for (i = 0; t[i] != 0 && i < 120u; i++) if (t[i] == '/') last = i;
  if (t[i] != 0) return FU_PLAN;                 /* path longer than the buffer */
  c->dir[0] = 0;
  if (last == 0u) return FU_OK;                  /* tmp at the volume root: no folder */
  for (n = 0; n < last; n++) c->dir[n] = t[n];
  c->dir[last] = 0;
  return FU_OK;
}

/* m1: a tmp left by a cut may have a garbled chain (a torn FAT sector). f_unlink would follow it
 * and free clusters of other files. Walk the chain read-only first: it must hold exactly
 * ceil(size / cluster) clusters in a link map that fits. Anything else: unlink nothing. */
static FuStatus stale_chain_ok(Ctx* c) {
  FRESULT fr = f_open(c->fp, c->j->tmp, FA_READ);
  uint32_t used, i, walked = 0u, want, csz;
  if (fr != FR_OK) return missing(fr) ? FU_OK : FU_IO;
  /* R1: a cut in step 2's allocation leaves a chain longer than the size (FAT written before the
   * directory size): consistent, owned by tmp alone. A finished tmp is larger than the ROM. */
  if (f_size(c->fp) <= FUSE_ROM_BYTES) { (void)f_close(c->fp); return FU_OK; }
  c->map[0] = MAP_DWORDS;
  c->fp->cltbl = c->map;
  fr = f_lseek(c->fp, CREATE_LINKMAP);
  used = c->map[0];
  c->fp->cltbl = 0;
  csz = (uint32_t)c->fp->obj.fs->csize * FF_MAX_SS;
  want = (uint32_t)((f_size(c->fp) + csz - 1u) / csz);
  (void)f_close(c->fp);
  if (fr == FR_DISK_ERR) return FU_IO;
  if (fr != FR_OK || used < 2u || used > MAP_DWORDS) return FU_SHARED_CHAIN;
  for (i = 0u; i + 2u < used && i < MAP_DWORDS; i += 2u) walked += c->map[1u + i];
  return walked == want ? FU_OK : FU_SHARED_CHAIN;
}

static FuStatus stage_stale(Ctx* c) {
  FuStatus st = fuse_sd_shared_chain(c->fp, c->j->tmp, c->j->out);
  FRESULT fr;
  if (st != FU_OK) return st;
  st = stale_chain_ok(c);
  if (st != FU_OK) return st;
  fr = f_unlink(c->j->tmp);
  if (fr != FR_OK && !missing(fr)) return FU_IO;
  st = dir_of_tmp(c);
  if (st != FU_OK) return st;
  if (c->dir[0] != 0) {
    fr = f_mkdir(c->dir);
    if (fr != FR_OK && fr != FR_EXIST) return FU_IO;
  }
  return FU_OK;
}

/* Pre-allocate by stretching the file 1 MiB at a time, syncing after each step. */
static FuStatus alloc_by_seek(Ctx* c, uint32_t total) {
  uint32_t target = 0u, guard;
  for (guard = 0; guard < 24u && target < total; guard++) {
    target = (total - target > MIB) ? target + MIB : total;
    if (f_lseek(c->fp, target) != FR_OK) return FU_IO;
    if (f_sync(c->fp) != FR_OK) return FU_IO;
    if (f_tell(c->fp) < target) return FU_NO_SPACE;
  }
  return target == total ? FU_OK : FU_IO;
}

static FuStatus count_runs(Ctx* c) {
  FRESULT fr;
  uint32_t used;
  c->map[0] = MAP_DWORDS;
  c->fp->cltbl = c->map;
  fr = f_lseek(c->fp, CREATE_LINKMAP);
  used = c->map[0];
  c->fp->cltbl = 0;
  if (fr != FR_OK && fr != FR_NOT_ENOUGH_CORE) return FU_IO;
  c->r->runs = used >= 4u ? (used - 2u) / 2u : 0u;
  if (fr == FR_NOT_ENOUGH_CORE || c->r->runs > MAX_RUNS) return FU_FRAGMENTED;
  return f_lseek(c->fp, 0) == FR_OK ? FU_OK : FU_IO;
}

static FuStatus stage_alloc(Ctx* c) {
  uint32_t total = c->j->plan->total;
  FRESULT fr = f_open(c->fp, c->j->tmp, FA_CREATE_NEW | FA_WRITE | FA_READ);
  FuStatus st;
  if (fr != FR_OK) return FU_IO;
  fr = f_expand(c->fp, total, 1);
  if (fr == FR_OK) {
#ifndef FUSE_TEST_SKIP_EXPAND_SYNC
    /* The chain must belong to a directory entry before any data, or a cut here strands it. */
    if (f_sync(c->fp) != FR_OK) return FU_IO;
#endif
  } else if (fr == FR_DENIED) {
    st = alloc_by_seek(c, total);
    if (st != FU_OK) return st;
  } else {
    return FU_IO;
  }
  st = count_runs(c);
  if (st != FU_OK) return st;
  return tick(c, FUSE_PH_PREPARE, 0u, total) ? FU_OK : FU_CANCELLED;
}

/* ---- steps 3-5: write, sync, check pass ------------------------------------------------------ */

static FuStatus stage_write(Ctx* c, uint32_t* crc_out) {
  uint32_t total = c->j->plan->total, pos = 0u, n = 0u, crc = 0u, guard;
  FuseScan scan;
  FuStatus st;
  memset(&scan, 0, sizeof scan);
  for (guard = 0; pos < total && guard < 4096u; guard++) {
    st = gen(c, pos, FUSE_CHUNK, c->a, &scan, &n);
    if (st != FU_OK) { c->r->fail_at = pos; return st; }
    if (!wr(c->fp, c->a, n)) { c->r->fail_at = pos; return FU_IO; }
    crc = fuse_crc32(crc, c->a, n);
    pos += n;
    if (!tick(c, FUSE_PH_WRITE, pos, total)) return FU_CANCELLED;
  }
  if (pos != total) return FU_IO;
  if (f_sync(c->fp) != FR_OK) return FU_IO;
  *crc_out = crc;
  return FU_OK;
}

static FuStatus stage_check(Ctx* c, uint32_t want_crc) {
  uint32_t total = c->j->plan->total, pos = 0u, crc = 0u, guard;
  FuStatus st;
  if (f_close(c->fp) != FR_OK) return FU_IO;
  if (f_open(c->fp, c->j->tmp, FA_READ) != FR_OK) return FU_IO;
  for (guard = 0; pos < total && guard < 4096u; guard++) {
    uint32_t want = total - pos < FUSE_CHUNK ? total - pos : FUSE_CHUNK, got = 0u;
    while (got < want) {                        /* regenerate the same span the write pass used */
      uint32_t m = 0u;
      st = gen(c, pos + got, want - got, c->a + got, 0, &m);
      if (st != FU_OK) { c->r->fail_at = pos + got; return st; }
      got += m;
    }
    if (!rd(c->fp, c->b, want)) { c->r->fail_at = pos; return FU_IO; }
    if (memcmp(c->a, c->b, want) != 0) {
      uint32_t i = 0u;
      while (c->a[i] == c->b[i]) i++;
      c->r->fail_at = pos + i;
      return FU_VERIFY;
    }
    crc = fuse_crc32(crc, c->b, want);
    pos += want;
    if (!tick(c, FUSE_PH_CHECK, pos, total)) return FU_CANCELLED;
  }
  if (pos != total || crc != want_crc) return FU_VERIFY;
  c->r->crc32 = crc;
  return FU_OK;
}

/* Close and delete tmp after a failure or cancel before the swap. */
static void drop_tmp(Ctx* c) {
  if (c->fp->obj.fs) (void)f_close(c->fp);
  (void)f_unlink(c->j->tmp);
}

/* ---- step 6: swap ------------------------------------------------------------------------------ */

static FuStatus stage_swap(Ctx* c) {
  FRESULT fr = f_close(c->fp);
  if (fr != FR_OK) return FU_IO;                  /* nothing replaced yet; step 1 frees tmp next run */
  /* From here the verified tmp is the only good copy: it is never deleted again (M1). A failed
   * unlink can leave a dirty directory window that a later f_unlink(tmp) would flush, taking
   * both entries with it. */
  fr = f_unlink(c->j->out);                       /* derived data: no .bak */
  if (fr != FR_OK && !missing(fr)) return FU_SWAP;
  return f_rename(c->j->tmp, c->j->out) == FR_OK ? FU_OK : FU_SWAP;
}

/* ---- step 7: confirm past the directory cache -------------------------------------------------- */

typedef struct { uint32_t pos, len; } Sample;

static uint32_t plan_samples(const FusePlan* p, Sample* s) {
  uint32_t n = 0u, k, last = p->total > FUSE_CHUNK ? p->total - FUSE_CHUNK : 0u;
  uint32_t rec = p->rec_off & ~(FUSE_ALIGN - 1u);
  s[n].pos = 0u; s[n].len = p->total < FUSE_CHUNK ? p->total : FUSE_CHUNK; n++;
  s[n].pos = rec; s[n].len = p->total - rec < FUSE_CHUNK ? p->total - rec : FUSE_CHUNK; n++;
  for (k = 1u; k * MIB + SAMPLE_SPAN <= p->total && n < MAX_SAMPLES - 1u; k++) {
    s[n].pos = k * MIB; s[n].len = SAMPLE_SPAN; n++;
  }
  s[n].pos = last; s[n].len = p->total - last; n++;
  return n;
}

static bool sample_ok(Ctx* c, const Sample* s, uint32_t* bad_at) {
  uint32_t got = 0u, m = 0u, guard;
  *bad_at = s->pos;
  if (f_lseek(c->fp, s->pos) != FR_OK || !rd(c->fp, c->b, s->len)) return false;
  for (guard = 0; got < s->len && guard < 64u; guard++) {
    if (gen(c, s->pos + got, s->len - got, c->a + got, 0, &m) != FU_OK) return false;
    got += m;
  }
  if (got != s->len || memcmp(c->a, c->b, s->len) != 0) return false;
  return true;
}

static FuStatus stage_confirm(Ctx* c) {
  const FusePlan* p = c->j->plan;
  Sample smp[MAX_SAMPLES];
  uint32_t n, i, bad = 0u;
  FRESULT fr;
  (void)f_mount(c->j->fs, "", 0);                 /* drop every cached directory/FAT sector */
  if (!c->j->reopen(c->j->reopen_ctx)) { c->r->why = UV_REOPEN; return FU_UNVERIFIED; }
  fr = f_stat(c->j->tmp, 0);
  if (fr != FR_NO_FILE) { c->r->why = UV_TMP_LEFT; return FU_UNVERIFIED; }
  if (f_open(c->fp, c->j->out, FA_READ) != FR_OK || f_size(c->fp) != p->total) {
    if (c->fp->obj.fs) (void)f_close(c->fp);
    c->r->why = UV_SIZE;
    return FU_UNVERIFIED;
  }
  n = plan_samples(p, smp);
  for (i = 0u; i < n; i++) {
    (void)tick(c, FUSE_PH_FINISH, i, n);          /* progress only: the swap is done */
    if (!sample_ok(c, &smp[i], &bad)) {
      (void)f_close(c->fp);
      c->r->why = UV_SAMPLE; c->r->fail_at = bad;
      return FU_UNVERIFIED;
    }
  }
  return f_close(c->fp) == FR_OK ? FU_OK : FU_IO;
}

/* ---- step 8: the Omega add-on cache ------------------------------------------------------------- */

static void clear_pat(Ctx* c) {
#ifndef FUSE_TEST_SKIP_PAT
  FRESULT fr;
  if (!c->j->pat) { c->r->pat_cleared = false; return; }   /* m5: no path, nothing cleared */
  fr = f_unlink(c->j->pat);
  c->r->pat_cleared = (fr == FR_OK || fr == FR_NO_FILE || fr == FR_NO_PATH);
#else
  (void)c;
#endif
}

/* ---- the run --------------------------------------------------------------------------------------- */

static FuStatus run_stages(Ctx* c) {
  uint32_t crc = 0u;
  bool exists = false;
  FuStatus st = out_check(c->fp, c->j->out, c->j->app_path, &exists);
  if (st != FU_OK) return st;                                   /* 0: guard, nothing touched */
  st = stage_stale(c);
  if (st != FU_OK) return st;                                   /* 1 */
  st = stage_alloc(c);
  if (st == FU_OK) st = stage_write(c, &crc);                   /* 2, 3-4 */
  if (st == FU_OK) st = stage_check(c, crc);                    /* 5 */
  if (st != FU_OK) { drop_tmp(c); return st; }
  st = stage_swap(c);                                           /* 6 */
  if (st != FU_OK) return st;
  st = stage_confirm(c);                                        /* 7: nothing is unlinked on a miss */
  if (st == FU_OK) clear_pat(c);                                /* 8 */
  return st;
}

FuStatus fuse_sd_run(const FuseJob* job, FuseResult* res) {
  Ctx c;
  FuStatus st;
  if (!res) return FU_PLAN;
  memset(res, 0, sizeof *res);
  if (!job_ok(job)) { put_result(res, FU_PLAN); return FU_PLAN; }
  memset(&c, 0, sizeof c);
  c.j = job; c.r = res;
  c.a = job->scratch + OFF_A; c.b = job->scratch + OFF_B;
  c.map = (DWORD*)(void*)(job->scratch + OFF_MAP);
  c.fp = (FIL*)(void*)(job->scratch + OFF_FIL);
  c.dir = (char*)(job->scratch + OFF_DIR);
  memset(c.fp, 0, sizeof(FIL));
  if (!job->app(job->plan->rec_off, c.magic, sizeof c.magic)) { put_result(res, FU_IO); return FU_IO; }
  st = run_stages(&c);
  put_result(res, st);
  return st;
}

/* ---- locating the running app file (rev 4) -------------------------------------------------------- */

static bool app_ok(const FuseApp* a, uint32_t need) {
  return a && a->app_len >= 0xC0u && a->rec_off >= 0xC0u && a->rec_off + FUSE_REC_BYTES <= a->app_len &&
         scratch_ok(a->scratch, a->scratch_len, need);
}

bool fuse_sd_is_app(const FuseApp* a, const char* path) {
  FIL* fp;
  uint32_t pos = 0u, n, crc = 0u, guard;
  bool ok = false;
  if (!path || !app_ok(a, FUSE_LOC_SCRATCH)) return false;
  fp = (FIL*)(void*)(a->scratch + LOC_OFF_FIL);
  if (f_open(fp, path, FA_READ) != FR_OK) return false;
  if (f_size(fp) == a->app_len) {                 /* a size mismatch ends here: no data read */
    ok = true;
    for (guard = 0; ok && pos < a->app_len && guard < 4096u; guard++) {
      n = a->app_len - pos < FUSE_CHUNK ? a->app_len - pos : FUSE_CHUNK;
      ok = rd(fp, a->scratch, n);
      if (ok) crc = fuse_app_crc(crc, pos, a->scratch, n, a->rec_off);
      pos += n;
    }
    ok = ok && pos == a->app_len && crc == a->app_crc;
  }
  (void)f_close(fp);
  return ok;
}

/* Trim spaces, CR and LF at both ends; returns the start, NUL-terminates in place. */
static char* trim_line(char* s) {
  uint32_t n = 0u;
  while (*s == ' ' || *s == '\t') s++;
  while (s[n] != 0) n++;
  while (n > 0u && (s[n - 1u] == ' ' || s[n - 1u] == '\r' || s[n - 1u] == '\n' || s[n - 1u] == '\t')) n--;
  s[n] = 0;
  return s;
}

FuStatus fuse_sd_find_hint(const FuseApp* a, char path[256]) {
  FIL* fp;
  char* line;
  char* t;
  uint32_t n, i;
  if (!path) return FU_NOT_FOUND;
  path[0] = 0;
  if (!app_ok(a, FUSE_LOC_SCRATCH)) return FU_NOT_FOUND;
  fp = (FIL*)(void*)(a->scratch + LOC_OFF_FIL);
  line = (char*)(a->scratch + LOC_OFF_LINE);
  if (f_open(fp, k_hint_path, FA_READ) != FR_OK) return FU_NOT_FOUND;
  line[0] = 0;
  t = f_gets(line, (int)LINE_BYTES, fp);
  (void)f_close(fp);
  if (!t) return FU_NOT_FOUND;
  t = trim_line(line);
  for (n = 0u; t[n] != 0; n++) { }
  if (n == 0u || n >= PATH_BYTES || t[0] != '/') return FU_NOT_FOUND;
  for (i = 0u; i <= n; i++) path[i] = t[i];
  if (!fuse_sd_is_app(a, path)) { path[0] = 0; return FU_NOT_FOUND; }
  return FU_OK;
}
