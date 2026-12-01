#!/bin/sh
# Builds the F1 host binaries into $FUSE_BIN_DIR (default: ${TMPDIR:-/tmp}/pls-fuse-bin):
#   host_fuse  (tests/host_fuse_test.c)   fuse_host  (tools/fuse_host.c)   host_fuse_text  host_known
# -Wall -Wextra -Werror. Does not run them.
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="${FUSE_BIN_DIR:-${TMPDIR:-/tmp}/pls-fuse-bin}"
mkdir -p "$BIN"
cd "$ROOT"
CF="-std=gnu11 -O1 -g -Wall -Wextra -Werror -I source -I tools"
cc $CF -DHOST_FUSE_CART tests/host_fuse_test.c source/fused_rom.c source/fuse_core.c source/rom_map.c tools/crc32.c -o "$BIN/host_fuse"
cc $CF tools/fuse_host.c source/fuse_core.c source/rom_map.c -o "$BIN/fuse_host"
cc $CF tests/host_fuse_text_test.c source/fuse_text.c -o "$BIN/host_fuse_text"
cc $CF -DROM_KNOWN_HOST_TEST tests/host_known_test.c source/rom_known.c source/fuse_crc_fast.iwram.c source/fuse_core.c source/rom_map.c -o "$BIN/host_known"
echo "build_fuse_host: OK ($BIN)"
