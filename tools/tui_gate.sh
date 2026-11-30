#!/usr/bin/env bash
# Trade UI v2 lane gate. Run from anywhere; it works on the worktree that contains it.
#   bash tools/tui_gate.sh LANE [--stack]
# Log: /tmp/gate-tui-LANE.log. Last line: "GATE GREEN LANE" or "GATE RED LANE: <step>".
# --stack also runs the STACKINFO builds + tools/stack_chain.py on both ELFs (worst + 2048
# must fit the IWRAM gap) -- it rebuilds build/ and build_turbo/, so it runs last.
# Never delivers anything. Needs: devkitARM at /opt/devkitpro, mGBA python bindings
# (VSD_MGBA_VENDOR), the fixtures + ROMs of the main checkout (PLS_FIXTURES, PLS_ROM_DIR).
set -Eeuo pipefail

LANE="${1:?usage: tui_gate.sh LANE [--stack]}"
STACK=0
[ "${2:-}" = "--stack" ] && STACK=1
LOG="/tmp/gate-tui-$LANE.log"
if [ -z "${TUI_GATE_INNER:-}" ]; then
  set +e
  TUI_GATE_INNER=1 bash "$0" "$@" 2>&1 | tee "$LOG"
  rc="${PIPESTATUS[0]}"
  exit "$rc"
fi

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
# 1. the shared export block (plan section 3)
PLS=/Users/guyshtainer/VSCodeProjects/gba-toolkit/projects/PokeLinkSim
export DEVKITPRO=/opt/devkitpro DEVKITARM=/opt/devkitpro/devkitARM
export PATH=/opt/devkitpro/devkitARM/bin:/opt/devkitpro/tools/bin:$PATH
export PDNA_DIR=/Users/guyshtainer/VSCodeProjects/gba-toolkit/projects/PokeDNA
export PLS_ROM_DIR=/Users/guyshtainer/VSCodeProjects/gba-toolkit/roms
export PLS_FIXTURES=$PLS/tests/fixtures
export VSD_MGBA_VENDOR=/Users/guyshtainer/VSCodeProjects/gba-toolkit/projects/rec2mp4/vendor
PY=/usr/local/bin/python3
TMPD="$(mktemp -d "${TMPDIR:-/tmp}/tui-gate-$LANE.XXXXXX")"
trap 'rm -rf "${TMPD:?}"' EXIT
# per-run host binaries (concurrent gates must not share /tmp/vsd_img and friends)
mkdir -p "$TMPD/bin"
export VSD_IMG_BIN="$TMPD/bin/vsd_img" VSD_HVSDIMG_BIN="$TMPD/bin/hvsdimg" MK_EVO_BIN="$TMPD/bin/mk_evo_fixture"
STEP=start
red() { echo "GATE RED $LANE: $STEP"; exit 1; }
trap 'red' ERR
step() { STEP="$1"; echo "=== $1"; }

# 2. sav_check
step "build sav_check"
# always rebuilt into $TMPD: the binary also links gen3_mon/gen3_box/trade, so an mtime test on
# sav_check.c alone could run a stale one. tools/sav_check (used by mk_card/chains) is refreshed from it.
cc -O1 -Isource -DTP_HOST tools/sav_check.c source/gen3_save.c source/gen3_mon.c source/gen3_box.c \
  source/trade.c source/data_tables.c source/gen3_names.c -o "$TMPD/bin/sav_check"
cp "$TMPD/bin/sav_check" tools/sav_check

# 3. host tests: compiled from the worktree, run with the main checkout's tests/ as cwd
# (they open fixtures/... relative to it). A test whose .c is not in the tree yet is skipped.
TESTCWD="$(dirname "$PLS_FIXTURES")"
S="$ROOT/source"
host() { # host NAME EXTRA_CFLAGS sources...   (NAME_test.c lives in tests/)
  local name="$1" cf="$2" mod; shift 2
  step "host $name"
  if [ ! -f "$ROOT/tests/${name}_test.c" ]; then
    # only the three tests of later lanes may be absent, and only while their module is
    case "$name" in
      host_tlist)     mod=tlist_core.c ;;
      host_tanim)     mod=trade_anim.c ;;
      host_romsprite) mod=rom_sprite.c ;;
      host_borrow)    mod=app_borrow.c ;;
      *) echo "tests/${name}_test.c is missing"; return 1 ;;
    esac
    if [ -f "$S/$mod" ]; then echo "source/$mod exists but tests/${name}_test.c does not"; return 1; fi
    echo "skip: tests/${name}_test.c not in the tree yet"; return 0
  fi
  # shellcheck disable=SC2086  # cf is a flag list on purpose
  cc -O1 $cf -I "$S" -DTP_HOST "$ROOT/tests/${name}_test.c" "$@" -o "$TMPD/$name"
  (cd "$TESTCWD" && "$TMPD/$name")
}
GEN="$S/gen3_save.c $S/gen3_mon.c $S/gen3_box.c $S/trade.c $S/data_tables.c $S/gen3_names.c"
# shellcheck disable=SC2086  # GEN is a source list on purpose
{
host host "" $GEN $S/record_mix.c $S/team_prefs.c
host host_tpick "" $S/tpick_core.c $GEN $S/record_mix.c
host host_tlist "" $S/tlist_core.c $GEN
host host_tanim "" $S/trade_anim.c
host host_cut "-Wall -Wextra" $S/textcut.c
host host_romart "" $S/rom_map.c $S/rom_lz77.c $S/rom_mon.c $S/rom_wallpaper.c $S/rom_hand.c
host host_romsprite "" $S/rom_sprite.c $S/rom_lz77.c $S/rom_map.c $S/rom_mon.c
host host_artbuf "-Wall" $S/artbuf.c
host host_nav "-Wall" $S/pls_nav.c
host host_borrow "-Wall" $S/app_borrow.c
}
step "host sf (PLS_SF_REQUIRE=1)"
PLS_SF_REQUIRE=1 sh tools/build_sf_host.sh
step "host vsdimg (build_vsd_host)"
sh tools/build_vsd_host.sh

# 4. builds + EWRAM floor
step "make, make turbo, make vsd"
make 2>&1 | tail -3
make turbo 2>&1 | tail -3
make vsd 2>&1 | tail -3
ewram_gate() { # ewram_gate ELF
  local sym eheap iheap sp
  sym="$(arm-none-eabi-nm "$1" | grep -E " (__eheap_start|__iheap_start|__sp_usr)$")"
  eheap=$(echo "$sym" | awk '$3=="__eheap_start"{print $1}')
  iheap=$(echo "$sym" | awk '$3=="__iheap_start"{print $1}')
  sp=$(echo "$sym" | awk '$3=="__sp_usr"{print $1}')
  local free=$(( 0x02040000 - 16#$eheap )) gap=$(( 16#$sp - 16#$iheap ))
  echo "$1: __eheap_start 0x$eheap __iheap_start 0x$iheap __sp_usr 0x$sp  EWRAM free $free B  IWRAM gap $gap B"
  arm-none-eabi-size "$1" | tail -1
  [ "$free" -ge 1024 ] || { echo "EWRAM free $free < 1024"; return 1; }
}
step "EWRAM free >= 1024 (stock)";  ewram_gate PokeLinkSim-artless.elf
step "EWRAM free >= 1024 (turbo)";  ewram_gate PokeLinkSim-Turbo.elf

# 5. port check
step "port_check"
bash tools/port_check.sh | tail -4

# 6. grep gates, live once the file/function exists
DMA='dma3_cpy|dma_cpy|DMA3|REG_DMA'
for f in box_oam.c trade_anim.c; do
  step "DMA grep $f"
  if [ -f "source/$f" ] && { [ "$f" = trade_anim.c ] || grep -q memcpy32 "source/$f"; }; then
    if grep -nE "$DMA" "source/$f"; then echo "DMA found in $f"; false; fi
  else echo "skip: not live yet"; fi
done
step "awk gate: sf_trade* only inside trade_core_call"
if grep -q '^static SfStatus trade_core_call(' source/main.c; then
  awk '/^static SfStatus trade_core_call\(/{f=1} /sf_trade_multi\(|sf_trade\(/{a++; if(f)o++} f&&/^}/{f=0} END{exit !(a>=1&&a==o)}' source/main.c
else echo "skip: trade_core_call not in main.c yet"; fi

step "gate 2: load_path callers are exactly the known set (stale-g_save closure)"
if grep -q '^static bool tf_ensure_side(' source/main.c; then
  got="$(awk '/^[A-Za-z_].*\) \{$/{fn=$0; sub(/\(.*/,"",fn); n=split(fn,w," "); fn=w[n]; sub(/^\*/,"",fn)} /load_path\(/{print fn}' source/main.c | sort | tr '\n' ' ')"
  want="backup_rolling browse_scan_kind ensure_loaded load_path setup_save tf_ensure_side "
  echo "load_path callers: $got"
  [ "$got" = "$want" ] || { echo "unexpected load_path caller set (want: $want)"; false; }
  # L5b review M3: the awk above attributes a call to the last one-line function header, so a call
  # inside a multi-line-signature function slips by; the raw counts below cannot be sidestepped.
  # 6 = the definition + 5 callers at 8ce5dee; 4 = the declaration + clears in load_path, trade_core_call, run_trade_flow.
  n_lp="$(grep -c 'load_path(' source/main.c)"
  [ "$n_lp" -eq 6 ] || { echo "load_path( count is $n_lp, expected 6 (re-derive after a reviewed lane)"; false; }
  n_gl="$(grep -cE '^(static int |[[:space:]]+)g_loaded_side = -1;' source/main.c)"
  [ "$n_gl" -eq 4 ] || { echo "'g_loaded_side = -1;' count is $n_gl, expected 4"; false; }
else echo "skip: tf_ensure_side not in main.c yet"; fi

# 7. cards + the baseline chain
step "cards"
for c in card card-evo card-rom; do
  [ -f "$HOME/.cache/pokelinksim-vsd/$c.img" ] || { sh tools/mk_card.sh >/dev/null; break; }
done
step "baseline chain"
rm -rf "/tmp/gate-tui-$LANE-baseline"
"$PY" tools/pls_trade_chain.py --rom PokeLinkSim-vsd.gba --out "/tmp/gate-tui-$LANE-baseline" --baseline | tail -8
step "baseline FireRed.sav == golden-sf/n1_B.sav (byte-exact)"
cmp "/tmp/gate-tui-$LANE-baseline/saves_FireRed.sav.post.sav" "$HOME/.cache/pokelinksim-vsd/golden-sf/n1_B.sav"
step "baseline Emerald.sav == golden-card/n1_A.sav (byte-exact, the A side)"
[ -f "$HOME/.cache/pokelinksim-vsd/golden-card/n1_A.sav" ] || sh tools/mk_golden_card.sh >/dev/null
echo "919579654d379c1a0888c380179e09ba8789905d82fabe024938e447e9f59366  $HOME/.cache/pokelinksim-vsd/golden-card/n1_A.sav" | shasum -a 256 -c -
cmp "/tmp/gate-tui-$LANE-baseline/saves_Emerald.sav.post.sav" "$HOME/.cache/pokelinksim-vsd/golden-card/n1_A.sav"

# 7b. ROM pose-swap path (L7 review F1): the probe image on card-rom, S3 box 5 (30 icons).
# Asserts A1 30 cached, A2 every swap return inside vblank (>= 160), A3 the pump drains 30/30 one frame
# after a pose flip, A4 a canary poke zeroes s_cache. A missing card-rom or ROM is a red, not a skip.
step "probe build (PLS_SWAP_PROBE)"
make VSD=1 BUILD=build-probe PROJ=PokeLinkSim-probe EXTRA_DEFS=-DPLS_SWAP_PROBE all 2>&1 | tail -1
step "ROM pose-swap probe (A1-A8 on card-rom)"
rm -rf "/tmp/gate-tui-$LANE-probe"
probe_out="/tmp/gate-tui-$LANE-probe.txt"
"$PY" tools/swap_probe.py --rom PokeLinkSim-probe.gba --out "/tmp/gate-tui-$LANE-probe" | tee "$probe_out"
n_pass="$(grep -c '^PASS A[1-8] ' "$probe_out" || true)"
[ "$n_pass" -eq 8 ] || { echo "swap_probe: $n_pass PASS lines, expected 8 (A1-A8)"; false; }
grep -q '^PASS A7 ' "$probe_out" && grep -q '^PASS A8 ' "$probe_out"

# 8. stack (rebuilds build/ and build_turbo/ with the call-graph flags; no -j: *.su races)
stack() { # stack ELF BUILD_DIR MAKE_TARGET
  step "stack build $3"; make "$3" STACKINFO=1 2>&1 | tail -1
  step "stack_chain $2"
  local out worst gap
  out="$("$PY" tools/stack_chain.py "$2" main --edge romart_read_cb=f_lseek --edge romart_read_cb=f_read --edge rom_read_at=romart_read_cb)"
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
STEP="done"
echo "GATE GREEN $LANE"
