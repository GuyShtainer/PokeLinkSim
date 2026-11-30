#!/bin/sh
# Builds and runs tests/host_sf_test.c: sf_trade_multi on the real FatFs over the RAM disk.
#   tools/build_sf_host.sh
# Env: PLS_FIXTURES (default tests/fixtures), PLS_SF_REQUIRE=1 (a missing fixture fails
# instead of skipping), PLS_SF_OUT (dir that receives the committed outputs).
# FF_USE_MKFS=1 is applied to a private copy of lib/fatfs, as build_vsd_host.sh does.
# Final line recorded 2026-11-30 (L0): "host_sf: all passed" then "build_sf_host: OK".
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${TMPDIR:-/tmp}/sf-host-$$"
mkdir -p "$OUT/fatfs"
trap 'rm -rf "${OUT:?}"' EXIT
cp "$ROOT"/lib/fatfs/*.c "$ROOT"/lib/fatfs/*.h "$OUT/fatfs/"
sed 's/^#define FF_USE_MKFS[[:space:]].*/#define FF_USE_MKFS 1/' "$ROOT/lib/fatfs/ffconf.h" > "$OUT/fatfs/ffconf.h"
grep -q '^#define FF_USE_MKFS 1' "$OUT/fatfs/ffconf.h" || { echo "FF_USE_MKFS override failed" >&2; exit 1; }
cd "$ROOT"
# R1: the host test proves sf_canon_dir; this proves main.c still restores the folder through it.
grep -Eq '^[[:space:]]*if \(sf_canon_dir\(last_dir, g_cwd, sizeof g_cwd\)\)' source/main.c || { echo "main.c no longer restores last_dir via sf_canon_dir" >&2; exit 1; }
cc -std=gnu11 -Wall -Wextra -Werror -O1 -DTP_HOST -Dsiprintf=sprintf -Dsniprintf=snprintf -Dvsniprintf=vsnprintf \
  -I tests/hostfat -I "$OUT/fatfs" -I source -I tools \
  tests/host_sf_test.c tests/host_log_stub.c source/savefile.c source/gen3_save.c source/gen3_mon.c \
  source/gen3_box.c source/trade.c source/record_mix.c source/team_prefs.c source/data_tables.c \
  source/gen3_names.c tools/crc32.c "$OUT/fatfs/ff.c" "$OUT/fatfs/ffunicode.c" tests/hostfat/ramdisk.c \
  -o "$OUT/host_sf"
"$OUT/host_sf"
echo "build_sf_host: OK"
