#!/bin/sh
# Builds and runs tests/host_fusesd_test.c: the fuse_sd engine on the real FatFs over the
# RAM disk (FAT32 and exFAT), plus a 16 MiB synthetic ROM generated at run time.
#   sh tools/build_fusesd_host.sh
# Env: FUSE_BIN_DIR (default ${TMPDIR:-/tmp}/pls-fuse-bin)  FUSE_SCRATCH (scratch dir, default
#      a fresh mktemp dir)  FUSESD_DEFS (extra -D flags, e.g. -DFUSE_TEST_SKIP_PAT)
#      FUSESD_SUFFIX (binary name suffix)  FUSESD_RUN=0 (build only).
# FF_USE_MKFS=1 is applied to a private copy of lib/fatfs, as build_sf_host.sh does.
# Exit code is the test's: 0 only when every CASE passed. Last lines: "CASES n/n".
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="${FUSE_BIN_DIR:-${TMPDIR:-/tmp}/pls-fuse-bin}"
OUT="$(mktemp -d "${TMPDIR:-/tmp}/fusesd-host.XXXXXX")"
trap 'rm -rf "${OUT:?}"' EXIT
mkdir -p "$BIN" "$OUT/fatfs"
cp "$ROOT"/lib/fatfs/*.c "$ROOT"/lib/fatfs/*.h "$OUT/fatfs/"
sed 's/^#define FF_USE_MKFS[[:space:]].*/#define FF_USE_MKFS 1/' "$ROOT/lib/fatfs/ffconf.h" > "$OUT/fatfs/ffconf.h"
grep -q '^#define FF_USE_MKFS 1' "$OUT/fatfs/ffconf.h" || { echo "FF_USE_MKFS override failed" >&2; exit 1; }
grep -q '^#define FF_USE_EXPAND 1' "$OUT/fatfs/ffconf.h" || { echo "FF_USE_EXPAND is not 1 in lib/fatfs/ffconf.h" >&2; exit 1; }
cd "$ROOT"
EXE="$BIN/host_fusesd${FUSESD_SUFFIX:-}"
# shellcheck disable=SC2086
cc -std=gnu11 -Wall -Wextra -Werror -O1 -g ${FUSESD_DEFS:-} -DTP_HOST \
  -I tests/hostfat -I "$OUT/fatfs" -I source -I tools \
  tests/host_fusesd_test.c source/fuse_sd.c source/fuse_core.c source/rom_map.c \
  tools/crc32.c "$OUT/fatfs/ff.c" "$OUT/fatfs/ffunicode.c" tests/hostfat/ramdisk.c \
  -o "$EXE"
echo "build_fusesd_host: built $EXE"
[ "${FUSESD_RUN:-1}" = "1" ] || exit 0
SCR="${FUSE_SCRATCH:-$(mktemp -d "${TMPDIR:-/tmp}/fusesd-scratch.XXXXXX")}"
mkdir -p "$SCR"
FUSE_SCRATCH="$SCR" "$EXE"
