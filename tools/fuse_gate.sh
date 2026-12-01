#!/usr/bin/env bash
# Fuse lane gate (F1 on; later lanes append). Run from anywhere; works on the worktree it is in.
#   bash tools/fuse_gate.sh LANE [--stack]
# Log: /tmp/gate-fuse-LANE.log. Last line: "GATE GREEN LANE" or "GATE RED LANE: <step>".
# First stage = tools/tui_gate.sh (no --stack). --stack then runs the STACKINFO builds and
# tools/stack_chain.py on both ELFs with the full fuse edge list (rebuilds build/, build_turbo/).
# Never delivers anything. Writes no ROM-derived number to any tracked file.
set -Eeuo pipefail

LANE="${1:?usage: fuse_gate.sh LANE [--stack]}"
STACK=0
[ "${2:-}" = "--stack" ] && STACK=1
LOG="/tmp/gate-fuse-$LANE.log"
if [ -z "${FUSE_GATE_INNER:-}" ]; then
  set +e
  FUSE_GATE_INNER=1 bash "$0" "$@" 2>&1 | tee "$LOG"
  rc="${PIPESTATUS[0]}"
  exit "$rc"
fi

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
export DEVKITPRO=/opt/devkitpro DEVKITARM=/opt/devkitpro/devkitARM
export PATH=/opt/devkitpro/devkitARM/bin:/opt/devkitpro/tools/bin:$PATH
export PDNA_DIR=/Users/guyshtainer/VSCodeProjects/gba-toolkit/projects/PokeDNA
export PLS_ROM_DIR=/Users/guyshtainer/VSCodeProjects/gba-toolkit/roms
export PLS_FIXTURES=/Users/guyshtainer/VSCodeProjects/gba-toolkit/projects/PokeLinkSim/tests/fixtures
export VSD_MGBA_VENDOR=/Users/guyshtainer/VSCodeProjects/gba-toolkit/projects/rec2mp4/vendor
export PLS_FUSE_REQUIRE=1
PY="$(command -v python3)"
SCR="$(mktemp -d "${TMPDIR:-/tmp}/fuse-gate-$LANE.XXXXXX")"
trap 'rm -rf "${SCR:?}"' EXIT
export FUSE_SCRATCH="$SCR" FUSE_BIN_DIR="$SCR/bin"
# Per-run host binaries: never the shared /tmp/vsd_img (another project's gate rebuilt it without
# `cat` on 2026-12-01 and turned F2 E1 RED). tui_gate sets its own; these cover the F2+ steps.
mkdir -p "$SCR/bin"
export VSD_IMG_BIN="$SCR/bin/vsd_img" VSD_HVSDIMG_BIN="$SCR/bin/hvsdimg" MK_EVO_BIN="$SCR/bin/mk_evo_fixture"
STEP=start
red() { echo "GATE RED $LANE: $STEP"; exit 1; }
trap 'red' ERR
step() { STEP="$1"; echo "=== $1"; }
MINCASES=30
FUSESD_CASES=152   # host_fusesd: the exact case total (n/n); a case lost to a silent return is RED
FUSETEXT_CASES=150 # host_fuse_text: the exact case total
KNOWN_CASES=22     # host_known: the exact case total (table + fast CRC equality); REAL 5/5 reads the 5 own dumps
FWRITE_MAIN=2      # grep -c f_write source/main.c on main (the fuse writes live in fuse_sd.c)
EWRAM_FREE_STOCK=2720 # EWRAM free on the stock ELF, +-8 B (no new EWRAM)
FUSESD_TIMEOUT=900 # seconds; a hang is RED
# tmo SECS CMD...: run with coreutils timeout (kills the whole run on expiry; 124). N1: no bash
# fallback, which killed only the wrapper and left a hung test binary running.
tmo() {
  local secs="$1" t; shift
  t="$(command -v timeout || command -v gtimeout || true)"
  [ -n "$t" ] || { echo "fuse_gate: needs coreutils timeout (brew install coreutils)" >&2; return 124; }
  "$t" "$secs" "$@"
}

step "tui_gate (existing gate, no --stack)"
bash tools/tui_gate.sh "$LANE"

step "build_fuse_host"
sh tools/build_fuse_host.sh

step "host_fuse"
export PLS_APP="$ROOT/PokeLinkSim-artless.gba" PLS_TURBO="$ROOT/PokeLinkSim-Turbo.gba"
"$FUSE_BIN_DIR/host_fuse" > "$SCR/hf.log"
tail -2 "$SCR/hf.log"
grep -qx 'ROMS 5/5' "$SCR/hf.log"
HF_N="$(sed -n 's|^CASES \([0-9]*\)/\([0-9]*\)$|\1 \2|p' "$SCR/hf.log")"
set -- $HF_N
[ "$1" = "$2" ] && [ "$1" -ge "$MINCASES" ] || { echo "host_fuse CASES $HF_N (need n/n, n >= $MINCASES)"; false; }
HF_LINE="host_fuse CASES $1/$2 ROMS 5/5"

step "host_known (known-dump table, fast CRC == fuse_crc32)"
"$FUSE_BIN_DIR/host_known" > "$SCR/hk.log"
tail -2 "$SCR/hk.log"
grep -qx 'REAL 5/5' "$SCR/hk.log"
HK_N="$(sed -n 's|^CASES \([0-9]*\)/\([0-9]*\)$|\1 \2|p' "$SCR/hk.log")"
set -- $HK_N
[ "$1" = "$2" ] && [ "$1" -eq "$KNOWN_CASES" ] || { echo "host_known CASES $HK_N (need exactly $KNOWN_CASES/$KNOWN_CASES)"; false; }
HK_LINE="host_known CASES $1/$2 REAL 5/5"

step "host_fuse_text (every string limit)"
"$FUSE_BIN_DIR/host_fuse_text" > "$SCR/ft.log"
tail -1 "$SCR/ft.log"
FT_N="$(sed -n 's|^CASES \([0-9]*\)/\([0-9]*\)$|\1 \2|p' "$SCR/ft.log")"
set -- $FT_N
[ "$1" = "$2" ] && [ "$1" -eq "$FUSETEXT_CASES" ] || { echo "host_fuse_text CASES $FT_N (need exactly $FUSETEXT_CASES/$FUSETEXT_CASES)"; false; }
FT_LINE="host_fuse_text CASES $1/$2"

step "f_write count in main.c unchanged (no new write site)"
[ "$(grep -c f_write source/main.c)" = "$FWRITE_MAIN" ] || { echo "f_write count $(grep -c f_write source/main.c) != $FWRITE_MAIN"; false; }

step "fuse_equiv"
bash tests/fuse_equiv.sh > "$SCR/fe.log"
tail -2 "$SCR/fe.log"
grep -qx 'ROMS 5/5' "$SCR/fe.log"
FE_N="$(sed -n 's|^CASES \([0-9]*\)/\([0-9]*\)$|\1 \2|p' "$SCR/fe.log")"
set -- $FE_N
[ "$1" = "$2" ] && [ "$1" -ge 25 ] || { echo "fuse_equiv CASES $FE_N (need n/n, n >= 25)"; false; }
FE_LINE="fuse_equiv CASES $1/$2 ROMS 5/5"

step "nm: record + salt, stamp == file size == __rom_end__ (stock, vsd)"
for pair in "PokeLinkSim-artless.elf PokeLinkSim-artless.gba" "PokeLinkSim-vsd.elf PokeLinkSim-vsd.gba"; do
  set -- $pair
  syms="$(arm-none-eabi-nm "$1")"
  grep -q ' g_pls_fuse$' <<<"$syms"            # here-strings: grep -q closing early broke the echo pipe under pipefail
  grep -q ' g_pls_stamp_salt$' <<<"$syms"
  rec=$(( 16#$(echo "$syms" | awk '$3=="g_pls_fuse"{print $1}') - 0x08000000 ))
  rend=$(( 16#$(echo "$syms" | awk '$3=="__rom_end__"{print $1}') - 0x08000000 ))
  fsz=$(wc -c < "$2" | tr -d ' ')
  stamped=$(od -An -tu4 -j $((rec + 16)) -N 4 "$2" | tr -d ' ')
  [ "$stamped" = "$fsz" ] && [ "$fsz" = "$rend" ] || { echo "$2: stamp $stamped file $fsz rom_end $rend"; false; }
  [ $((fsz + 511 + 16*1024*1024 + 0x2400)) -le $((20*1024*1024)) ] || { echo "$2: fused size over 20 MiB"; false; }
  echo "$2: stamp == file size == __rom_end__ ($fsz B), fused image fits 20 MiB"
done

step "fuse_rom --check PokeLinkSim-artless.gba"
"$PY" -I tools/fuse_rom.py --check PokeLinkSim-artless.gba | tee "$SCR/chk.log"
grep -qx 'not fused, record found once, stamp ok' "$SCR/chk.log"

step "magic occurs once in source/ (n2 greps)"
for f in source/fuse_core.c source/fuse_core.h source/fused_rom.c source/fused_rom.h; do
  [ "$(grep -c 'PLS_FUSE' "$f" || true)" = 0 ] || { echo "$f spells the magic"; false; }
done
[ "$(grep -rn "'P','L','S'" source | wc -l | tr -d ' ')" = 1 ] || { echo "magic initialiser count != 1"; false; }

step "no ROM-derived data tracked"
if git ls-files | grep -Ei '\.(gba|sav|vram|oam|pal)$|\.gba\.tmp$'; then echo "binary artifact tracked"; false; fi

# stack: worst chain + 2048 must fit the IWRAM gap, with the full fuse edge list
EDGES=(--edge romart_read_cb=f_lseek --edge romart_read_cb=f_read --edge rom_read_at=romart_read_cb
       --edge rom_read_at=fused_rom_read --edge fuse_sd_run=f_expand --edge fuse_sd_run=f_mount
       # F3b indirect edges (review m7): the engine's callbacks, and the picker's accept callbacks
       --edge fuse_sd_run=app_bytes --edge fuse_sd_run=fuse_rom_rd --edge fuse_sd_run=fuse_reopen
       --edge fuse_sd_run=fuse_tick --edge fuse_sd_is_app=app_bytes
       --edge pick_gba=accept_app --edge pick_gba=art_rom_try)
ewram_gate() { # ewram_gate ELF
  local sym eheap iheap sp
  sym="$(arm-none-eabi-nm "$1" | grep -E " (__eheap_start|__iheap_start|__sp_usr)$")"
  eheap=$(echo "$sym" | awk '$3=="__eheap_start"{print $1}')
  iheap=$(echo "$sym" | awk '$3=="__iheap_start"{print $1}')
  sp=$(echo "$sym" | awk '$3=="__sp_usr"{print $1}')
  local free=$(( 0x02040000 - 16#$eheap )) gap=$(( 16#$sp - 16#$iheap ))
  echo "$1: EWRAM free $free B  IWRAM gap $gap B"
  [ "$free" -ge 1024 ] || { echo "EWRAM free $free < 1024"; return 1; }
  case "$1" in PokeLinkSim-artless.elf)
    [ "$free" -ge $((EWRAM_FREE_STOCK - 8)) ] && [ "$free" -le $((EWRAM_FREE_STOCK + 8)) ] \
      || { echo "EWRAM free $free not within 8 B of $EWRAM_FREE_STOCK"; return 1; } ;; esac
}
stack() { # stack ELF BUILD_DIR MAKE_TARGET
  step "stack build $3"; make "$3" STACKINFO=1 2>&1 | tail -1
  step "stack_chain $2"
  local out worst gap
  out="$("$PY" tools/stack_chain.py "$2" main "${EDGES[@]}")"
  echo "$out" | tail -3
  worst=$(echo "$out" | awk '/^TOTAL/{print $2}')
  gap=$(ewram_gate "$1" | sed -n 's/.*IWRAM gap \([0-9]*\) B.*/\1/p')
  [ -n "$worst" ] && [ -n "$gap" ] || { echo "stack: no TOTAL or gap"; return 1; }
  echo "$1: worst chain $worst B, gap $gap B, margin $((gap - worst)) B (need >= 2048)"
  [ $((worst + 2048)) -le "$gap" ]
}
if [ "$STACK" = 1 ]; then
  stack PokeLinkSim-artless.elf build rebuild
  stack PokeLinkSim-Turbo.elf build_turbo turbo-rebuild
fi
step "build_fusesd_host + host_fusesd (fuse_sd engine, FAT32 + exFAT)"
tmo "$FUSESD_TIMEOUT" sh tools/build_fusesd_host.sh > "$SCR/fs.log" || { tail -3 "$SCR/fs.log"; grep " FAIL" "$SCR/fs.log" || true; false; }
tail -2 "$SCR/fs.log"
FS_N="$(sed -n 's|^CASES \([0-9]*\)/\([0-9]*\)$|\1 \2|p' "$SCR/fs.log")"
set -- $FS_N
[ "$1" = "$2" ] && [ "$1" -eq "$FUSESD_CASES" ] || { echo "host_fusesd CASES $FS_N (need exactly $FUSESD_CASES/$FUSESD_CASES)"; false; }
FS_LINE="host_fusesd CASES $1/$2"
! grep -q ' FAIL' "$SCR/fs.log"

# Planted-red builds: each mutant must exit non-zero AND fail its named case.
planted() {
  step "planted red $1 (must fail $2)"
  if FUSESD_DEFS="-DFUSE_TEST_SKIP_$1" FUSESD_SUFFIX="_$1" tmo "$FUSESD_TIMEOUT" sh tools/build_fusesd_host.sh > "$SCR/pr-$1.log" 2>&1; then
    echo "planted-red $1 stayed GREEN"; false
  fi
  grep -q "^CASE $2 FAIL" "$SCR/pr-$1.log" || { echo "planted-red $1 did not fail $2"; false; }
  PR_LINES="$PR_LINES
planted-red $1: RED ($2 FAIL) ok"
}
PR_LINES=""
planted EXPAND_SYNC balance_cut_1_fat32
planted PAT pat_cleared_fat32
planted OUT_GUARD out_artless_kept_fat32


# ---- F2 fused-reader (self-contained block): E1 "same picture", 5 games (plan section 7) ----------------
# Fused vs SD art: VRAM/OAM/palette dumps of the box view and summary, the crossing frame, other-card and
# tail-pad variants, and the planted-red (fused dumps must DIFFER from the artless no-art dumps).
# Fused images and card copies live under $SCR only and are removed per run. Prints "GAMES n/5".
step "F2 E1 same picture (fused vs SD art, 5 games)"
sh tools/build_vsd_host.sh >/dev/null
for c in card-noanim card-rom-Emerald card-rom-Emerald-noanim card-rom-Ruby card-rom-Ruby-noanim \
         card-rom-Sapphire card-rom-Sapphire-noanim card-rom-FireRed card-rom-FireRed-noanim \
         card-rom-LeafGreen card-rom-LeafGreen-noanim; do
  [ -f "$HOME/.cache/pokelinksim-vsd/$c.img" ] || { MK_CARD_FUSE=1 sh tools/mk_card.sh >/dev/null; break; }
done
make vsd 2>&1 | tail -1
"$PY" tools/pls_trade_chain.py --smoke --rom PokeLinkSim-vsd.gba --card card --out "$SCR/smoke" | tee "$SCR/smoke.log"
grep -qx 'CASES 3/3' "$SCR/smoke.log"  # 3 since tui-gaps added the untilz: case (6364ba1)
"$PY" tools/fuse_e1.py --out "$SCR/e1" | tee "$SCR/e1.log"
grep -qx 'GAMES 5/5' "$SCR/e1.log"
E1_LINE="E1 same picture $(grep -x 'GAMES 5/5' "$SCR/e1.log")"
# ---- end F2 block ----------------------------------------------------------------------------------------

# ---- F3b on-cart fuse (E2 byte identity, E2b locate, E3 faults, E4 refusals; plan section 7) --------------
step "F3b E2/E2b/E3/E4 (on-cart fuse in mGBA)"
make vsd 2>&1 | tail -1
"$PY" tools/fuse_e2.py --out "$SCR/e2" | tee "$SCR/e2.log"
grep -qx 'E2 GAMES 2/2' "$SCR/e2.log"
grep -qx 'E2b CASES 2/2' "$SCR/e2.log"
grep -qx 'E3 CASES 5/5' "$SCR/e2.log"
grep -qx 'E4 CASES 6/6' "$SCR/e2.log"
grep -qx 'E5 CASES 3/3' "$SCR/e2.log"
grep -q '^PLANTED-RED E2: .*: ok$' "$SCR/e2.log"
grep -q '^PLANTED-RED E3: .*: ok$' "$SCR/e2.log"
E2_LINES="$(grep -E '^(E2 GAMES|E2b CASES|E3 CASES|E4 CASES|E5 CASES|PLANTED-RED)' "$SCR/e2.log")"
# F3c planted-red: rom_known_match forced true (-DROM_KNOWN_PLANT_ALL) -> the flipped-game cases must go RED.
step "F3c planted-red: rom_known_match forced true, E5 must fail the flipped cases"
rm -rf build-vsd-pr PokeLinkSim-vsd-pr.elf PokeLinkSim-vsd-pr.gba PokeLinkSim-vsd-pr.map
make VSD=1 BUILD=build-vsd-pr PROJ=PokeLinkSim-vsd-pr EXTRA_DEFS=-DROM_KNOWN_PLANT_ALL all 2>&1 | tail -1
if FUSE_E2_STEM=PokeLinkSim-vsd-pr "$PY" tools/fuse_e2.py --out "$SCR/e5pr" --only e5 > "$SCR/e5pr.log" 2>&1; then
  echo "planted-red E5 stayed GREEN"; false
fi
grep -q '^  FAIL fusing the flipped game' "$SCR/e5pr.log" || { echo "planted-red E5 did not fail the fuse case"; false; }
grep -q '^  FAIL picking the flipped game' "$SCR/e5pr.log" || { echo "planted-red E5 did not fail the Art ROM case"; false; }
E5_PR="$(grep -m1 '^E5 CASES' "$SCR/e5pr.log")"
rm -rf build-vsd-pr PokeLinkSim-vsd-pr.elf PokeLinkSim-vsd-pr.gba PokeLinkSim-vsd-pr.map
PR_LINES="$PR_LINES
planted-red E5 (rom_known_match forced true): RED ($E5_PR, both flipped cases FAIL) ok"
# ---- end F3b block ----------------------------------------------------------------------------------------

# ---- F4 proofs: --check on every artifact, stock artless + Emerald boots, three planted-reds ---------------
step "F4 --check on every artifact, fused boot, planted-reds (app code, record size, tail pad)"
"$PY" tools/fuse_f4.py --out "$SCR/f4" | tee "$SCR/f4.log"
grep -qx 'F4 CHECK 3/3' "$SCR/f4.log"
grep -qx 'F4 BOOT ok' "$SCR/f4.log"
grep -qx 'F4 PLANTED-RED 3/3' "$SCR/f4.log"
F4_LINES="$(grep -E '^F4 (CHECK|BOOT|PLANTED-RED)' "$SCR/f4.log")"
# ---- end F4 block ------------------------------------------------------------------------------------------
STEP="done"
echo "$E1_LINE"
echo "$F4_LINES"
echo "$E2_LINES"
echo "$FT_LINE"
echo "$HK_LINE"
echo "$HF_LINE"
echo "$FE_LINE"
echo "$FS_LINE"
echo "$PR_LINES" | sed 1d
echo "GATE GREEN $LANE"
