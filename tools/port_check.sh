#!/usr/bin/env bash
# Verbatim-port check: every row below pins a line range of a file in this repo to the line
# range it was copied from in PokeDNA @ce6b63d4 (read-only reference repo). The script prints
# the diff of each row and FAILS when any diff line is not matched by the row's allow-regex
# (renames / include paths / listed removals). A clean row prints "identical".
# Usage: tools/port_check.sh        env: PDNA_DIR (default below)
set -euo pipefail

PIN="ce6b63d4"
HERE="$(cd "$(dirname "$0")/.." && pwd)"
PDNA_DIR="${PDNA_DIR:-$HERE/../PokeDNA}"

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
# rom_lz77.c = map_render.c L13-44, L45-144, L202-205, L207-234, L236-238 (L11 rd16 is unused here, omitted).
row source/rom_lz77.c       5  36 source/map_render.c     13  44
row source/rom_lz77.c      38 137 source/map_render.c     45 144
row source/rom_lz77.c     139 142 source/map_render.c    202 205
row source/rom_lz77.c     144 151 source/map_render.c    207 214
row source/rom_lz77.c     153 171 source/map_render.c    216 234
row source/rom_lz77.c     173 175 source/map_render.c    236 238
# rom_lz77.h: the mr_lz77_x / mr_hash_span prototypes (map_render.h L98-106, L108-114).
row source/rom_lz77.h      26  34 source/map_render.h     98 106
row source/rom_lz77.h      36  42 source/map_render.h    108 114

# --- L2 summary-full: sprite reader + animation family table (whole-file ports) ---
# --- F1 fuse: find_records (verbatim; the rest of fuse_rom.py is adapted)
row tools/fuse_rom.py   71  79 tools/fuse_rom.py   76  84
row source/mon_anim.c    2  31 source/mon_anim.c    1  30
row source/mon_anim.h    2   9 source/mon_anim.h    1   8
row source/rom_sprite.h  2 209 source/rom_sprite.h  1 208
# rom_sprite.c: only the map_render.h include (L6 upstream) is renamed to rom_lz77.h.
row source/rom_sprite.c  2 393 source/rom_sprite.c  1 392 '#include "(map_render|rom_lz77)\.h"'

# --- L3 pc-picker: the proportional 5x7 face + text group (ui.c), all verbatim ---
row source/ui_font.c   2 118 source/ui_font.c  1 117
row source/ui_font.h   2  63 source/ui_font.h  1  62
row source/ui_ascii.c  2  39 source/ui_ascii.c 1  38
row source/ui_ascii.h  2  42 source/ui_ascii.h 1  41
row source/ui.c      300 302 source/ui.c     129 131
row source/ui.c      305 377 source/ui.c     338 410
row source/ui.c      380 396 source/ui.c     602 618
# tight-spacing family + type chip (ui_type_chip) appended verbatim at the end of ui.c.
row source/ui.c      398 477 source/ui.c     471 550
row source/ui.c      479 564 source/ui.c     620 705
# arrow cursor arrays: the weak attribute dropped and the two symbols renamed (definition lines only).
row source/box_oam.c  152 190 source/art_fallbacks.c 270 308 '(arrow_cursor_pal|arrow_cursor_tiles|hand_oam_pal|hand_oam_cursor_tiles)\['
# L7: the bounce pose of the hand, verbatim (weak attribute dropped, 4-byte alignment added on the definition line).
row source/box_oam.c  192 225 source/art_fallbacks.c 345 378 '(hand_oam_bounce_tiles)\['

eof source/rom_map.c 562; eof source/rom_map.h 348; eof source/rom_mon.c 329; eof source/rom_mon.h 174
eof source/rom_wallpaper.c 335; eof source/rom_wallpaper.h 211; eof source/rom_hand.c 133; eof source/rom_hand.h 138
eof source/rom_lz77.c 175
eof source/mon_anim.c 31; eof source/mon_anim.h 9; eof source/rom_sprite.c 393; eof source/rom_sprite.h 209
eof source/ui_font.c 118; eof source/ui_font.h 63; eof source/ui_ascii.c 39; eof source/ui_ascii.h 42
gap source/rom_map.c 1; gap source/rom_map.h 1; gap source/rom_mon.c 1; gap source/rom_mon.h 1
gap source/rom_wallpaper.c 1; gap source/rom_wallpaper.h 1; gap source/rom_hand.c 1; gap source/rom_hand.h 1
row source/pls_summary.c 40 43 source/gen3_contest.h 83 86
row source/pls_summary.c 44 51 source/pdna_edit.c 49 56
row source/pls_summary.c 52 76 source/pdna_summary.c 1043 1067
gap source/mon_anim.c 1; gap source/mon_anim.h 1; gap source/rom_sprite.c 1; gap source/rom_sprite.h 1
gap source/rom_lz77.c 1 2 3 4 37 138 143 152 172
gap source/ui_font.c 1; gap source/ui_font.h 1; gap source/ui_ascii.c 1; gap source/ui_ascii.h 1
gap source/ui.c 299 303 304 378 379 397 478

# L7: box_oam.c is DMA-free (CPU copies only; PokeDNA 2026-08-23 A/B).
if grep -nE 'dma3_cpy|dma_cpy|DMA3|REG_DMA' "$HERE/source/box_oam.c"; then echo "FAIL source/box_oam.c uses DMA"; fail=1; fi

echo "port_check: $rows rows, $([ $fail -eq 0 ] && echo clean || echo FAILED)"
exit $fail
