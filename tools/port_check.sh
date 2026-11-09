#!/usr/bin/env bash
# Verbatim-port check: every row below pins a line range of a file in this repo to the line
# range it was copied from in PokeDNA @ce6b63d4 (read-only reference repo). The script prints
# the diff of each row and FAILS when any diff line is not matched by the row's allow-regex
# (renames / include paths / listed removals). A clean row prints "identical".
# Usage: tools/port_check.sh        env: PDNA_DIR (default below)
set -euo pipefail

PDNA_DIR="${PDNA_DIR:-/Users/guyshtainer/VSCodeProjects/gba-toolkit/projects/PokeDNA}"
PIN="ce6b63d4"
HERE="$(cd "$(dirname "$0")/.." && pwd)"

if [ "$(git -C "$PDNA_DIR" cat-file -t "$PIN" 2>/dev/null)" != "commit" ]; then
  echo "port_check: commit $PIN not found in $PDNA_DIR" >&2
  exit 2
fi

fail=0
rows=0

# row <dst_file> <first> <last> <pdna_file> <a> <b> [allow-regex]
row() {
  dst="$1"; first="$2"; last="$3"; src="$4"; a="$5"; b="$6"; allow="${7:-}"
  rows=$((rows + 1))
  out="$(diff <(git -C "$PDNA_DIR" show "$PIN:$src" | sed -n "${a},${b}p") \
              <(sed -n "${first},${last}p" "$HERE/$dst") || true)"
  if [ -z "$out" ]; then
    echo "ok   $dst L$first-$last == $src L$a-$b (identical)"
    return
  fi
  bad="$(printf '%s\n' "$out" | grep -E '^[<>]' | { if [ -n "$allow" ]; then grep -Ev "$allow" || true; else cat; fi; })"
  if [ -n "$bad" ]; then
    echo "FAIL $dst L$first-$last vs $src L$a-$b"
    printf '%s\n' "$out"
    fail=1
  else
    echo "ok   $dst L$first-$last ~ $src L$a-$b (only allowed differences:)"
    printf '%s\n' "$out" | sed 's/^/       /'
  fi
}

eof() { got=$(wc -l < "$HERE/$1" | tr -d ' '); [ "$got" -eq "$2" ] || { echo "FAIL $1: $got lines, expected $2"; fail=1; }; }
gap() { f="$1"; shift; for n in "$@"; do l="$(sed -n "${n}p" "$HERE/$f")"
  printf '%s\n' "$l" | grep -Eq '^$|^#include (<string\.h>|"rom_[a-z0-9_]+\.h")|^/\* ported verbatim from PokeDNA ' \
  || { echo "FAIL $f L$n not verbatim/whitelisted: $l"; fail=1; }; done; }

# Whole-file ports: line 1 of the destination is the provenance comment.
row source/rom_map.c        2 562 source/rom_map.c        1 561
row source/rom_map.h        2 348 source/rom_map.h        1 347
row source/rom_mon.c        2 329 source/rom_mon.c        1 328
row source/rom_mon.h        2 174 source/rom_mon.h        1 173
row source/rom_wallpaper.h  2 211 source/rom_wallpaper.h  1 210
row source/rom_hand.h       2 138 source/rom_hand.h       1 137
# rom_wallpaper.c: only the map_render.h include (L28 upstream) is renamed to rom_lz77.h.
row source/rom_wallpaper.c  2 335 source/rom_wallpaper.c  1 334 '#include "(map_render|rom_lz77)\.h"'
# rom_hand.c: hand_gate.h include + the #if gate (L3-L11) and its #endif (L143) removed.
row source/rom_hand.c       2   3 source/rom_hand.c        1   2
row source/rom_hand.c       4 133 source/rom_hand.c       12 141
# rom_lz77.c = map_render.c L13-44, L45-144, L202-205, L236-238 (L11 rd16 is unused here, omitted).
row source/rom_lz77.c       5  36 source/map_render.c     13  44
row source/rom_lz77.c      38 137 source/map_render.c     45 144
row source/rom_lz77.c     139 142 source/map_render.c    202 205
row source/rom_lz77.c     144 146 source/map_render.c    236 238

eof source/rom_map.c 562; eof source/rom_map.h 348; eof source/rom_mon.c 329; eof source/rom_mon.h 174
eof source/rom_wallpaper.c 335; eof source/rom_wallpaper.h 211; eof source/rom_hand.c 133; eof source/rom_hand.h 138
eof source/rom_lz77.c 146
gap source/rom_map.c 1; gap source/rom_map.h 1; gap source/rom_mon.c 1; gap source/rom_mon.h 1
gap source/rom_wallpaper.c 1; gap source/rom_wallpaper.h 1; gap source/rom_hand.c 1; gap source/rom_hand.h 1
gap source/rom_lz77.c 1 2 3 4 37 138 143

echo "port_check: $rows rows, $([ $fail -eq 0 ] && echo clean || echo FAILED)"
exit $fail
