/* NEW (pls-902, F3a). The FatFs engine that writes the fused file on the SD card.
 * FatFs + fuse_core only: no tonc, no GBA headers, so tests/host_fusesd_test.c runs it on the
 * PC over the RAM disk. Nothing in the app calls it yet (F3b wires the screens).
 *
 * Spec: docs/plans/fuse-users-rom.md section 2 (steps 0-8), 1f (OS-mode, f_write trap),
 * 1i (the /PATCH cache), 9b (legal conditions). Writes are Omega-only: the caller gates.
 *
 * Every byte handed to f_write sits in the caller's scratch (EWRAM on the cart), never in
 * the ROM window: app bytes arrive through FuseAppFn (a memcpy from 0x08000000+off on the
 * cart), ROM bytes through the RomReadFn (FatFs on the ROM file). */
#ifndef FUSE_SD_H
#define FUSE_SD_H

#include <stdint.h>
#include <stdbool.h>
#include "ff.h"
#include "fuse_core.h"

/* Bytes of the running app image [off, off+len) into dst (normal mode, never in an SD op). */
typedef bool (*FuseAppFn)(uint32_t off, void* dst, uint32_t len);
/* Progress and cancel point. Return false to cancel (honoured until the swap, step 6). */
typedef bool (*FuseTickFn)(int phase, uint32_t done, uint32_t total, void* ctx);
/* Restore the app's art after the step-7 remount (GBA: romart_close + romart_open). */
typedef bool (*FuseReopenFn)(void* ctx);

enum { FUSE_PH_PREPARE = 0, FUSE_PH_WRITE = 1, FUSE_PH_CHECK = 2, FUSE_PH_FINISH = 3 };

typedef struct {
  const FusePlan* plan;
  FuseAppFn app;
  RomReadFn rom; void* rom_ctx;
  FATFS* fs;
  FuseReopenFn reopen; void* reopen_ctx;
  const char* app_path;   /* the proven running artless file */
  const char* tmp;        /* APP_DIR "/fuse.tmp" */
  const char* out;        /* <folder of app_path>/PokeLinkSim.gba */
  const char* pat;        /* "/PATCH/PokeLinkSim.pat" */
  uint8_t* scratch;       /* 4-aligned RAM, at least FUSE_RUN_SCRATCH bytes */
  uint32_t scratch_len;
  FuseTickFn tick; void* tick_ctx;
} FuseJob;

typedef enum {
  FU_OK, FU_CANCELLED, FU_NO_SPACE, FU_FRAGMENTED, FU_IO, FU_VERIFY, FU_UNVERIFIED,
  FU_SHARED_CHAIN, FU_MAGIC_IN_ROM, FU_PLAN, FU_OUT_KEEP, FU_NOT_FOUND,
  FU_SWAP      /* step 6 failed after the check: the verified image is kept as tmp (M1) */
} FuStatus;

/* Screen 3 text for FU_SWAP, each line <= 25 chars. It must NOT say nothing was changed: the old
 * output may be gone, and the new file is kept under the tmp name. */
#define FUSE_SWAP_LINE1 "Replace did not finish."
#define FUSE_SWAP_LINE2 "New copy kept as fuse.tmp"
#define FUSE_SWAP_LINE3 "Old file may be gone."
#define FUSE_SWAP_LINE4 "Fuse again to rebuild."

enum { UV_NONE, UV_REOPEN, UV_TMP_LEFT, UV_SIZE, UV_SAMPLE };

typedef struct {
  FuStatus st;
  uint8_t why;            /* UV_* when st == FU_UNVERIFIED */
  bool pat_cleared;
  uint32_t fail_at;       /* image offset of the failure, where one exists */
  uint32_t runs;          /* fragments of the new file (0 before step 2 ends) */
  uint32_t crc32;         /* CRC32 of the verified image (FU_OK, FU_UNVERIFIED) */
} FuseResult;

/* Scratch layout of fuse_sd_run (all 4-aligned): chunk A 32 KiB, chunk B 32 KiB, the link-map
 * table (128 DWORDs), one FIL, a 128 B path buffer. Locate calls need the first 32 KiB, one
 * FIL and a 512 B line. FUSE_RUN_SCRATCH / FUSE_LOC_SCRATCH are upper bounds with room for FIL. */
#define FUSE_CHUNK        32768u
#define FUSE_RUN_SCRATCH  (2u * FUSE_CHUNK + 512u + 704u + 128u)
#define FUSE_LOC_SCRATCH  (FUSE_CHUNK + 704u + 512u)

_Static_assert(sizeof(FIL) <= 704u, "FIL grew: raise the scratch budget in fuse_sd.h");

/* Free space of the volume (FSInfo/FAT count as f_getfree reports it; an estimate, a stale
 * FSInfo is handled by the real allocation in fuse_sd_run). FU_NO_SPACE when free < need + 2
 * clusters; *free_kib is filled either way. FU_IO on a read error. */
FuStatus fuse_sd_free(FATFS* fs, uint32_t need, uint32_t* free_kib);

/* Steps 0-8. Writes nothing outside tmp/out/pat; leaves the old output alone until the new
 * file has checked out. */
FuStatus fuse_sd_run(const FuseJob* job, FuseResult* res);

/* ---- locate the running app file (rev 4) ---- */
typedef struct { uint32_t app_len, app_crc, rec_off; uint8_t* scratch; uint32_t scratch_len; } FuseApp;

/* First line of /SAVER/Recently play.txt, trimmed, then fuse_sd_is_app. FU_OK (path filled) or
 * FU_NOT_FOUND (any miss, a missing file included; never FU_IO). */
FuStatus fuse_sd_find_hint(const FuseApp* app, char path[256]);
/* Size first (no read on a mismatch), then the stamp CRC over the file. */
bool fuse_sd_is_app(const FuseApp* app, const char* path);
/* Cases 5 and 6 of section 2: false when out is app_path (case-blind) or is an existing file that
 * does not look like a fused PokeLinkSim (size in (16 MiB, 20 MiB], title at 0xA0). *exists
 * tells whether out is there. Uses one FIL on the stack (call it from the UI, not the engine). */
bool fuse_sd_out_ok(const char* out, const char* app_path, bool* exists);

/* Step 1's test, exposed so the host test reaches the two-empty-files branch (rev 4's step 0
 * refuses a 0 B out before step 1 runs). FU_SHARED_CHAIN only when both files exist and
 * start on the same non-zero cluster; FU_OK otherwise; FU_IO on an error other than
 * "no such file". Opens read-only, closes before returning. */
FuStatus fuse_sd_shared_chain(FIL* fp, const char* tmp, const char* out);

#endif /* FUSE_SD_H */
