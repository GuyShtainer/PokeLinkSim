/*
 * vsd_img -- the virtual-SD image factory (docs/kb/virtual-sd-harness.md). See
 * vsd_img.h for the entry points. "Never a second FAT implementation": this tool links
 * the project's own lib/fatfs/ff.c over tests/hostfat/ramdisk.c.
 *
 * Build (CLI) -- tools/build_vsd_host.sh does exactly this:
 *   cc -std=c11 -Wall -Wextra -DFF_USE_MKFS=1 -Dsiprintf=sprintf \
 *      -I tests/hostfat -I lib/fatfs -I tools \
 *      tools/vsd_img.c tools/host_walk.c tools/crc32.c \
 *      lib/fatfs/ff.c lib/fatfs/ffunicode.c tests/hostfat/ramdisk.c -o /tmp/vsd_img
 *
 * Build (linked by a host test, main() stripped):
 *   same, plus -DVSD_IMG_NO_MAIN, and the test's own .c/.o instead of a `main` call.
 *
 * Usage:
 *   vsd_img mkimg OUT.img SIZE_MB [TEMPLATE_DIR [APP_DIR]]
 *   vsd_img list IMG
 *   vsd_img patch IMG PATH FILE
 *   vsd_img cat IMG PATH            (file bytes to stdout)
 *   vsd_img ls IMG DIR              (DIR's entries in raw f_readdir order, one name per line)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "ff.h"
#include "diskio.h"
#include "ramdisk.h"
#include "crc32.h"
#include "host_walk.h"
#include "vsd_img.h"

/* One volume mounted at a time -- this tool never needs two. Matches every existing
 * hostfat test's own s_fs/s_work statics (tests/host_savefat_test.c:44-45). */
static FATFS s_fs;
static BYTE  s_work[FF_MAX_SS * 2];

/* ============================= raw image <-> RAM disk ========================== */

static int dump_image(const char* out_path, unsigned sectors) {
  FILE* f = fopen(out_path, "wb");
  if (!f) { fprintf(stderr, "vsd_img: cannot create %s\n", out_path); return 1; }
  unsigned char buf[FF_MAX_SS];
  unsigned s;
  int rc = 0;
  for (s = 0; s < sectors; s++) {
    if (disk_read(0, buf, s, 1) != RES_OK) {
      fprintf(stderr, "vsd_img: dump read failed at sector %u\n", s);
      rc = 1; break;
    }
    if (fwrite(buf, 1, sizeof buf, f) != sizeof buf) {
      fprintf(stderr, "vsd_img: short write to %s\n", out_path);
      rc = 1; break;
    }
  }
  /* fclose() flushes libc's own write buffer -- a late flush failure (disk full,
   * quota) after every fwrite() above reported success is exactly the class of bug the
   * verified-write pattern exists to catch on the GBA side; check it here too. */
  if (fclose(f) != 0) {
    fprintf(stderr, "vsd_img: fclose(%s) failed (late flush error)\n", out_path);
    rc = 1;
  }
  return rc;
}

/* Loads `in_path` into a freshly rd_init'd RAM disk. Returns the sector count (>=0)
 * on success, -1 on any failure (message already on stderr). */
static long load_image(const char* in_path) {
  FILE* f = fopen(in_path, "rb");
  if (!f) { fprintf(stderr, "vsd_img: cannot open %s\n", in_path); return -1; }
  if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
  long sz = ftell(f);
  if (sz <= 0 || (sz % FF_MAX_SS) != 0) {
    fprintf(stderr, "vsd_img: %s is not a %d-byte-sector-aligned image (%ld bytes)\n",
            in_path, FF_MAX_SS, sz);
    fclose(f); return -1;
  }
  rewind(f);
  unsigned sectors = (unsigned)(sz / FF_MAX_SS);
  rd_init(sectors);
  unsigned char buf[FF_MAX_SS];
  unsigned s;
  for (s = 0; s < sectors; s++) {
    if (fread(buf, 1, sizeof buf, f) != sizeof buf) {
      fprintf(stderr, "vsd_img: short read from %s\n", in_path);
      fclose(f); return -1;
    }
    if (disk_write(0, buf, s, 1) != RES_OK) {
      fprintf(stderr, "vsd_img: load write failed at sector %u\n", s);
      fclose(f); return -1;
    }
  }
  fclose(f);
  return (long)sectors;
}

/* ============================= mkimg ============================================ */

/* mkdir every path component of `img_dir` ("/app/sub" -> "/app" then "/app/sub"). FR_EXIST is not an error -- the same directory can be visited via
 * two different template files. */
static int mkdir_p_image(const char* img_dir) {
  char buf[FF_LFN_BUF + 1];
  size_t n = strlen(img_dir);
  if (n == 0 || n >= sizeof buf) return 1;
  strcpy(buf, img_dir);
  size_t i;
  for (i = 1; i < n; i++) {
    if (buf[i] != '/') continue;
    buf[i] = '\0';
    FRESULT fr = f_mkdir(buf);
    if (fr != FR_OK && fr != FR_EXIST) {
      fprintf(stderr, "vsd_img: f_mkdir %s failed (fr=%d)\n", buf, fr);
      return 1;
    }
    buf[i] = '/';
  }
  FRESULT fr = f_mkdir(buf);
  if (fr != FR_OK && fr != FR_EXIST) {
    fprintf(stderr, "vsd_img: f_mkdir %s failed (fr=%d)\n", buf, fr);
    return 1;
  }
  return 0;
}

static int copy_file_into_image(const char* host_path, const char* img_path) {
  FILE* hf = fopen(host_path, "rb");
  if (!hf) { fprintf(stderr, "vsd_img: cannot open %s\n", host_path); return 1; }
  FIL fp;
  FRESULT fr = f_open(&fp, img_path, FA_WRITE | FA_CREATE_ALWAYS);
  if (fr != FR_OK) {
    fprintf(stderr, "vsd_img: f_open %s failed (fr=%d)\n", img_path, fr);
    fclose(hf); return 1;
  }
  unsigned char buf[4096];
  size_t n;
  int rc = 0;
  while ((n = fread(buf, 1, sizeof buf, hf)) > 0) {
    UINT bw = 0;
    fr = f_write(&fp, buf, (UINT)n, &bw);
    if (fr != FR_OK || bw != (UINT)n) {
      fprintf(stderr, "vsd_img: f_write %s failed (fr=%d, bw=%u/%zu)\n",
              img_path, fr, (unsigned)bw, n);
      rc = 1; break;
    }
  }
  /* f_close's own FRESULT is FatFs' equivalent late-flush signal -- a dirty
   * cluster/FAT-table write that fails here would otherwise be silent. */
  FRESULT fr_close = f_close(&fp);
  if (fr_close != FR_OK) {
    fprintf(stderr, "vsd_img: f_close %s failed (fr=%d)\n", img_path, fr_close);
    rc = 1;
  }
  fclose(hf);
  return rc;
}

typedef struct { const char* template_root; int rc; } CopyTreeCtx;

static int copy_tree_cb(const char* relpath, int is_dir, void* ud) {
  CopyTreeCtx* ctx = (CopyTreeCtx*)ud;
  char img_path[FF_LFN_BUF + 2];
  int n = snprintf(img_path, sizeof img_path, "/%s", relpath);
  if (n < 0 || (size_t)n >= sizeof img_path) { ctx->rc = 1; return 1; }

  if (is_dir) {
    if (mkdir_p_image(img_path)) { ctx->rc = 1; return 1; }
    return 0;
  }
  char host_path[1024];
  n = snprintf(host_path, sizeof host_path, "%s/%s", ctx->template_root, relpath);
  if (n < 0 || (size_t)n >= sizeof host_path) { ctx->rc = 1; return 1; }
  if (copy_file_into_image(host_path, img_path)) { ctx->rc = 1; return 1; }
  return 0;
}

int vsdimg_mkimg(const char* out_path, unsigned size_mb, const char* template_dir,
                 const char* app_dir) {
  if (size_mb == 0 || size_mb > 512) {
    fprintf(stderr, "vsd_img: mkimg size_mb out of range (%u)\n", size_mb);
    return 1;
  }
  unsigned sectors = size_mb * (1024u * 1024u / FF_MAX_SS);
  f_mount(0, "", 0);
  rd_init(sectors);

  /* FM_FAT forces FAT12/16 (never FAT32/exFAT). FM_SFD = no partition table, matching
   * load_image's flat-sector-0-is-the-volume-boot-record assumption above.
   *
   * n_fat=2 (two FATs, the ubiquitous real-card default) plus an explicit post-mount
   * FS_FAT16 check below make "this mounted, so it must be a real card's shape"
   * load-bearing: a small size_mb quietly builds FAT12, which no real card ships as. */
  MKFS_PARM opt = { FM_FAT | FM_SFD, 2, 1, 0, 0 };
  FRESULT fr = f_mkfs("", &opt, s_work, sizeof s_work);
  if (fr != FR_OK) { fprintf(stderr, "vsd_img: f_mkfs failed (fr=%d)\n", fr); return 1; }
  fr = f_mount(&s_fs, "", 1);
  if (fr != FR_OK) { fprintf(stderr, "vsd_img: f_mount failed (fr=%d)\n", fr); return 1; }
  if (s_fs.fs_type != FS_FAT16) {
    fprintf(stderr, "vsd_img: mkimg built fs_type=%d, not FAT16 -- use >= 16 MiB "
                     "(a real card is never FAT12)\n", s_fs.fs_type);
    f_mount(0, "", 0);
    return 1;
  }

  if (app_dir && app_dir[0]) {
    char img_app[FF_LFN_BUF + 2];
    int an = snprintf(img_app, sizeof img_app, "/%s", app_dir);
    if (an < 0 || (size_t)an >= sizeof img_app || mkdir_p_image(img_app)) {
      fprintf(stderr, "vsd_img: cannot create app dir %s\n", app_dir);
      return 1;
    }
  }

  if (template_dir) {
    CopyTreeCtx ctx = { template_dir, 0 };
    if (host_walk_tree(template_dir, copy_tree_cb, &ctx) != 0 || ctx.rc) {
      fprintf(stderr, "vsd_img: copying template %s failed\n", template_dir);
      return 1;
    }
  }

  f_mount(0, "", 0); /* flush + unmount before the raw dump */
  return dump_image(out_path, sectors);
}

/* ============================= list ============================================= */

typedef struct { char path[FF_LFN_BUF + 2]; FSIZE_t size; uint32_t crc; } ListEntry;

typedef struct {
  ListEntry* entries;
  size_t count, cap;
  int rc;
} ListCtx;

static int list_push(ListCtx* lc, const char* path, FSIZE_t size, uint32_t crc) {
  if (lc->count == lc->cap) {
    size_t newcap = lc->cap ? lc->cap * 2 : 64;
    ListEntry* p = (ListEntry*)realloc(lc->entries, newcap * sizeof *p);
    if (!p) return 1;
    lc->entries = p;
    lc->cap = newcap;
  }
  ListEntry* e = &lc->entries[lc->count++];
  strncpy(e->path, path, sizeof e->path - 1);
  e->path[sizeof e->path - 1] = '\0';
  e->size = size;
  e->crc = crc;
  return 0;
}

static int crc_file(const char* img_path, FSIZE_t size, uint32_t* out_crc) {
  FIL fp;
  FRESULT fr = f_open(&fp, img_path, FA_READ);
  if (fr != FR_OK) return 1;
  uint32_t crc = 0;
  unsigned char buf[4096];
  FSIZE_t left = size;
  int rc = 0;
  while (left > 0) {
    UINT want = (left > sizeof buf) ? (UINT)sizeof buf : (UINT)left;
    UINT br = 0;
    fr = f_read(&fp, buf, want, &br);
    if (fr != FR_OK || br != want) { rc = 1; break; }
    crc = crc32_update(crc, buf, br);
    left -= br;
  }
  /* Read-only close: nothing was ever written through `fp`, so there is no dirty
   * buffer a late flush could lose -- (void) documents that choice explicitly. */
  (void)f_close(&fp);
  if (rc) return rc;
  *out_crc = crc;
  return 0;
}

/* Recursive walk of the IMAGE's own directory tree (f_opendir/f_readdir -- FatFs'
 * DIR, unrelated to tools/host_walk.c's use of POSIX DIR; see host_walk.h for why
 * those two live in separate translation units). Bounded depth (16) matches the FAT
 * short-path practical ceiling and gives loop 2 (golden rule 2) a provable bound. */
static int list_walk(const char* img_dir, ListCtx* lc, int depth) {
  if (depth > 16) { fprintf(stderr, "vsd_img: directory nesting too deep at %s\n", img_dir); return 1; }
  DIR d;
  FRESULT fr = f_opendir(&d, img_dir);
  if (fr != FR_OK) { fprintf(stderr, "vsd_img: f_opendir %s failed (fr=%d)\n", img_dir, fr); return 1; }
  int rc = 0;
  for (;;) {
    FILINFO fno;
    fr = f_readdir(&d, &fno);
    if (fr != FR_OK) { rc = 1; break; }
    if (fno.fname[0] == '\0') break; /* end of directory */

    char child[FF_LFN_BUF + 2];
    int n = snprintf(child, sizeof child, "%s%s%s", img_dir,
                      (img_dir[strlen(img_dir) - 1] == '/') ? "" : "/", fno.fname);
    if (n < 0 || (size_t)n >= sizeof child) { rc = 1; break; }

    if (fno.fattrib & AM_DIR) {
      if (list_walk(child, lc, depth + 1)) { rc = 1; break; }
    } else {
      uint32_t crc = 0;
      if (crc_file(child, fno.fsize, &crc)) { rc = 1; break; }
      if (list_push(lc, child, fno.fsize, crc)) { rc = 1; break; }
    }
  }
  (void)f_closedir(&d);   /* read-only walk, same rationale as crc_file's f_close */
  return rc;
}

static int list_cmp(const void* a, const void* b) {
  return strcmp(((const ListEntry*)a)->path, ((const ListEntry*)b)->path);
}

int vsdimg_list(const char* img_path, FILE* out) {
  if (load_image(img_path) < 0) return 1;
  FRESULT fr = f_mount(&s_fs, "", 1);
  if (fr != FR_OK) { fprintf(stderr, "vsd_img: f_mount %s failed (fr=%d)\n", img_path, fr); return 1; }

  ListCtx lc = { 0, 0, 0, 0 };
  int rc = list_walk("/", &lc, 0);
  f_mount(0, "", 0);
  if (rc) { free(lc.entries); return 1; }

  qsort(lc.entries, lc.count, sizeof *lc.entries, list_cmp);
  size_t i;
  for (i = 0; i < lc.count; i++) {
    ListEntry* e = &lc.entries[i];
    fprintf(out, "%s %lu %08x\n", e->path, (unsigned long)e->size, e->crc);
  }
  free(lc.entries);
  return 0;
}

/* ============================= patch ============================================ */

int vsdimg_patch(const char* img_path, const char* target_path, const char* src_file) {
  long sectors = load_image(img_path);
  if (sectors < 0) return 1;
  FRESULT fr = f_mount(&s_fs, "", 1);
  if (fr != FR_OK) { fprintf(stderr, "vsd_img: f_mount %s failed (fr=%d)\n", img_path, fr); return 1; }

  int rc = copy_file_into_image(src_file, target_path);

  f_mount(0, "", 0);
  if (rc) return 1;
  return dump_image(img_path, (unsigned)sectors);
}

/* ============================= cat ============================================== */

int vsdimg_cat(const char* img_path, const char* target_path, FILE* out) {
  if (!img_path || !target_path || !out) return 1;
  if (load_image(img_path) < 0) return 1;
  FRESULT fr = f_mount(&s_fs, "", 1);
  if (fr != FR_OK) { fprintf(stderr, "vsd_img: f_mount %s failed (fr=%d)\n", img_path, fr); return 1; }

  FIL fp;
  fr = f_open(&fp, target_path, FA_READ);
  if (fr != FR_OK) {
    fprintf(stderr, "vsd_img: f_open %s failed (fr=%d)\n", target_path, fr);
    f_mount(0, "", 0);
    return 1;
  }
  unsigned char buf[4096];
  FSIZE_t left = f_size(&fp);
  int rc = 0;
  while (left > 0) {
    UINT want = (left > sizeof buf) ? (UINT)sizeof buf : (UINT)left;
    UINT br = 0;
    fr = f_read(&fp, buf, want, &br);
    if (fr != FR_OK || br != want) { rc = 1; break; }
    if (fwrite(buf, 1, br, out) != br) { rc = 1; break; }
    left -= br;
  }
  (void)f_close(&fp);   /* read-only */
  f_mount(0, "", 0);
  if (rc) fprintf(stderr, "vsd_img: reading %s failed\n", target_path);
  return rc;
}

/* ============================= ls =============================================== */

/* Upper bound on the entries one ls prints (golden rule 2). */
#define LS_MAX_ENTRIES 4096

int vsdimg_ls(const char* img_path, const char* dir_path, FILE* out) {
  if (!img_path || !dir_path || !out) return 1;
  if (load_image(img_path) < 0) return 1;
  FRESULT fr = f_mount(&s_fs, "", 1);
  if (fr != FR_OK) { fprintf(stderr, "vsd_img: f_mount %s failed (fr=%d)\n", img_path, fr); return 1; }
  DIR d;
  fr = f_opendir(&d, dir_path);
  if (fr != FR_OK) {
    fprintf(stderr, "vsd_img: f_opendir %s failed (fr=%d)\n", dir_path, fr);
    f_mount(0, "", 0);
    return 1;
  }
  int rc = 0;
  for (int i = 0; i < LS_MAX_ENTRIES; i++) {
    FILINFO fno;
    fr = f_readdir(&d, &fno);
    if (fr != FR_OK) { rc = 1; break; }
    if (fno.fname[0] == '\0') break;   /* end of directory */
    if (fprintf(out, "%s\n", fno.fname) < 0) { rc = 1; break; }
  }
  (void)f_closedir(&d);   /* read-only */
  f_mount(0, "", 0);
  if (rc) fprintf(stderr, "vsd_img: listing %s failed\n", dir_path);
  return rc;
}

/* ============================= CLI =============================================== */

#ifndef VSD_IMG_NO_MAIN
static void usage(const char* argv0) {
  fprintf(stderr,
    "usage:\n"
    "  %s mkimg OUT.img SIZE_MB [TEMPLATE_DIR [APP_DIR]]\n"
    "  %s list IMG\n"
    "  %s patch IMG PATH FILE\n"
    "  %s cat IMG PATH\n"
    "  %s ls IMG DIR\n",
    argv0, argv0, argv0, argv0, argv0);
}

int main(int argc, char** argv) {
  if (argc < 2) { usage(argv[0]); return 2; }
  if (strcmp(argv[1], "mkimg") == 0) {
    if (argc < 4 || argc > 6) { usage(argv[0]); return 2; }
    unsigned size_mb = (unsigned)strtoul(argv[3], NULL, 10);
    const char* tmpl = (argc >= 5) ? argv[4] : NULL;
    const char* app  = (argc == 6) ? argv[5] : NULL;
    return vsdimg_mkimg(argv[2], size_mb, tmpl, app) ? 1 : 0;
  }
  if (strcmp(argv[1], "list") == 0) {
    if (argc != 3) { usage(argv[0]); return 2; }
    return vsdimg_list(argv[2], stdout) ? 1 : 0;
  }
  if (strcmp(argv[1], "patch") == 0) {
    if (argc != 5) { usage(argv[0]); return 2; }
    return vsdimg_patch(argv[2], argv[3], argv[4]) ? 1 : 0;
  }
  if (strcmp(argv[1], "cat") == 0) {
    if (argc != 4) { usage(argv[0]); return 2; }
    return vsdimg_cat(argv[2], argv[3], stdout) ? 1 : 0;
  }
  if (strcmp(argv[1], "ls") == 0) {
    if (argc != 4) { usage(argv[0]); return 2; }
    return vsdimg_ls(argv[2], argv[3], stdout) ? 1 : 0;
  }
  usage(argv[0]);
  return 2;
}
#endif /* VSD_IMG_NO_MAIN */
