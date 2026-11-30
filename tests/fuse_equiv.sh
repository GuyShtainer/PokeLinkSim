#!/usr/bin/env bash
# Script-vs-C equivalence for the fuser: tools/fuse_rom.py against tools/fuse_host (the cart
# chunk loop on stdio). One "CASE <name> PASS|FAIL: <why>" line per case, then "CASES p/t",
# then "ROMS n/5" as the LAST line. Exit 1 on any FAIL; under PLS_FUSE_REQUIRE=1 also unless n == 5.
# Env: FUSE_SCRATCH (scratch dir, never the repo), FUSE_BIN_DIR (holds fuse_host),
#      PLS_APP (default <repo>/PokeLinkSim-artless.gba), PLS_TURBO (default beside PLS_APP),
#      PLS_ROM_DIR (the user's own ROMs). No ROM byte, size, CRC or hash is written here.
set -Eeuo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
S="${FUSE_SCRATCH:?FUSE_SCRATCH not set}/equiv.$$"
BIN="${FUSE_BIN_DIR:?FUSE_BIN_DIR not set}"
APP="${PLS_APP:-$ROOT/PokeLinkSim-artless.gba}"
TURBO="${PLS_TURBO:-$(dirname "$APP")/PokeLinkSim-Turbo.gba}"
RD="${PLS_ROM_DIR:-}"
REQ="${PLS_FUSE_REQUIRE:-0}"
FR=(python3 -I "$ROOT/tools/fuse_rom.py")
ST=(python3 -I "$ROOT/tools/stamp_app_crc.py")
mkdir -p "$S"
trap 'rm -rf "${S:?}"' EXIT
PASS=0; TOTAL=0; FAILS=0
pass() { TOTAL=$((TOTAL+1)); PASS=$((PASS+1)); echo "CASE $1 PASS"; }
fail() { TOTAL=$((TOTAL+1)); FAILS=$((FAILS+1)); echo "CASE $1 FAIL: $2"; }
rc() { set +e; "$@" >/dev/null 2>&1; local r=$?; set -e; echo "$r"; }

# helpers: byte surgery in scratch copies (python3 -I, stdlib)
cat > "$S/mut.py" <<'PY'
import sys, struct
op, src, dst = sys.argv[1:4]
b = bytearray(open(src, "rb").read())
r = b.find(b"PLS_FUSE")
def lit(lo, hi, old, new):
    for i in range(lo, min(hi, len(b)) - 3, 4):
        if struct.unpack_from("<I", b, i)[0] == old:
            struct.pack_into("<I", b, i, new); return
    sys.exit("literal not found")
n = len(b)
if op == "unstamp":   b[r+16:r+24] = bytes(8)
elif op == "word0":   struct.pack_into("<I", b, 0, 0xEA000000 | ((n + 0x10 - 8) // 4))
elif op == "iwram":   lit(0, n, 0x03FFFFFC, 0x03007FF4)
elif op == "spusr":   lit(0, 0x200, 0x03007F00, 0x03007E80)
elif op == "all3":
    struct.pack_into("<I", b, 0, 0xEA000000 | ((n + 0x10 - 8) // 4))
    lit(0, n, 0x03FFFFFC, 0x03007FF4); lit(0, 0x200, 0x03007F00, 0x03007E80)
elif op == "grow":    b += bytes(0x3FDC00 + 1 - n)       # app_len + 511 + 16 MiB + tail > 20 MiB
elif op == "double":  b += b"PLS_FUSE" + bytes(16)
else: sys.exit("bad op")
open(dst, "wb").write(b)
PY
mut() { python3 -I "$S/mut.py" "$@"; }

[ -f "$APP" ] || { echo "no app: $APP"; exit 1; }
FIRST=""
for g in Emerald Ruby Sapphire FireRed LeafGreen; do [ -f "$RD/$g.gba" ] && { FIRST="$RD/$g.gba"; break; }; done
CLEAN="$S/clean.gba"
if [ -n "$FIRST" ]; then "${FR[@]}" "$APP" "$FIRST" -o "$CLEAN" >/dev/null; fi

parity() { # parity NAME WANT APP ROM   (same exit code from script and fuse_host, equal to WANT)
  local a b
  a=$(rc "${FR[@]}" "$3" "$4" -o "$S/par_py.gba"); b=$(rc "$BIN/fuse_host" "$3" "$4" "$S/par_c.gba")
  rm -f "$S/par_py.gba" "$S/par_c.gba"
  if [ "$a" = "$2" ] && [ "$b" = "$2" ]; then pass "$1"; else fail "$1" "script=$a host=$b want=$2"; fi
}

if [ -n "$FIRST" ]; then
  head -c $((15*1048576)) "$FIRST" > "$S/trunc.gba";                    parity refuse_truncated_rom 7 "$APP" "$S/trunc.gba"
  cp "$FIRST" "$S/retitle.gba"; printf 'X' | dd of="$S/retitle.gba" bs=1 seek=160 conv=notrunc 2>/dev/null
  parity refuse_retitled_rom 2 "$APP" "$S/retitle.gba"
  cp "$FIRST" "$S/ver.gba"; printf '\x09' | dd of="$S/ver.gba" bs=1 seek=188 conv=notrunc 2>/dev/null
  parity refuse_unpinned_version 2 "$APP" "$S/ver.gba"
  cp "$FIRST" "$S/magic.gba"; printf 'PLS_FUSE' | dd of="$S/magic.gba" bs=1 seek=5242880 conv=notrunc 2>/dev/null
  parity refuse_magic_in_rom 6 "$APP" "$S/magic.gba"
  [ -f "$TURBO" ] && parity refuse_turbo_app 5 "$TURBO" "$FIRST" || fail refuse_turbo_app "no turbo image at $TURBO"
  mut unstamp "$APP" "$S/unst.gba";                                     parity refuse_unstamped_app 5 "$S/unst.gba" "$FIRST"
  for op in word0 iwram spusr all3; do
    mut $op "$APP" "$S/pat_$op.gba";                                    parity "refuse_patched_app_$op" 5 "$S/pat_$op.gba" "$FIRST"
  done
  parity refuse_fused_input_without_force 3 "$CLEAN" "$FIRST"
  mut grow "$APP" "$S/big.gba"; "${ST[@]}" "$S/big.gba";                parity refuse_over_limit 4 "$S/big.gba" "$FIRST"
  rm -f "$S"/{trunc,retitle,ver,magic,unst,big}.gba "$S"/pat_*.gba
  # F3c (9b-6d): one flipped byte outside the header -> its own exit code (9), OUT untouched.
  # Script only: the C host has no table; the cart's check is the pre-pass (rom_known_match).
  cp "$FIRST" "$S/flip.gba"; printf '\x5A' | dd of="$S/flip.gba" bs=1 seek=4194304 conv=notrunc 2>/dev/null
  cmp -s "$FIRST" "$S/flip.gba" && fail refuse_not_exact_dump "scratch copy was not changed"
  mkdir -p "$S/ne"; printf 'keep' > "$S/ne/out.gba"
  r=$(rc "${FR[@]}" "$APP" "$S/flip.gba" -o "$S/ne/out.gba")
  msg=$("${FR[@]}" "$APP" "$S/flip.gba" -o "$S/ne/out.gba" 2>&1 >/dev/null || true)
  if [ "$r" = 9 ] && [ "$(cat "$S/ne/out.gba")" = keep ] && [ "$(ls "$S/ne")" = "out.gba" ] \
     && grep -q 'Not an exact dump' <<<"$msg" && grep -q '^Use an unmodified dump of your own cartridge\.$' <<<"$msg"
  then pass refuse_not_exact_dump; else fail refuse_not_exact_dump "rc=$r or OUT/message wrong"; fi
  rm -rf "$S/flip.gba" "$S/ne"

  # --force on a fused input equals a clean fuse
  "${FR[@]}" --force "$CLEAN" "$FIRST" -o "$S/forced.gba" >/dev/null 2>&1 && cmp -s "$S/forced.gba" "$CLEAN" \
    && pass force_equals_clean || fail force_equals_clean "forced output differs"
  rm -f "$S/forced.gba"
  # the default output name, and the refusal when it is the input
  mkdir -p "$S/d1" "$S/d2"; cp "$APP" "$S/d1/PokeLinkSim.gba"; cp "$APP" "$S/d2/app.gba"
  r=$(rc "${FR[@]}" "$S/d1/PokeLinkSim.gba" "$FIRST")
  if [ "$r" = 1 ] && cmp -s "$S/d1/PokeLinkSim.gba" "$APP"; then pass default_out_is_input_refused; else fail default_out_is_input_refused "rc=$r or input changed"; fi
  r=$(rc "${FR[@]}" "$S/d1/PokeLinkSim.gba" "$FIRST" -o "$S/d1/PokeLinkSim.gba")
  if [ "$r" = 1 ] && cmp -s "$S/d1/PokeLinkSim.gba" "$APP"; then pass explicit_out_is_input_refused; else fail explicit_out_is_input_refused "rc=$r or input changed"; fi
  r=$(rc "${FR[@]}" "$S/d2/app.gba" "$FIRST")
  if [ "$r" = 0 ] && cmp -s "$S/d2/PokeLinkSim.gba" "$CLEAN"; then pass default_out_is_PokeLinkSim_gba; else fail default_out_is_PokeLinkSim_gba "rc=$r or output differs"; fi
  # rev 4 (lane R): an existing OUT is replaced only when it is itself a fused PokeLinkSim
  mkdir -p "$S/og"; cp "$APP" "$S/og/PokeLinkSim.gba"
  r=$(rc "${FR[@]}" "$APP" "$FIRST" -o "$S/og/PokeLinkSim.gba")
  if [ "$r" = 8 ] && cmp -s "$S/og/PokeLinkSim.gba" "$APP"; then pass out_artless_kept; else fail out_artless_kept "rc=$r or OUT changed"; fi
  head -c 1024 "$APP" > "$S/og/foreign.gba"; cp "$S/og/foreign.gba" "$S/og/foreign.ref"
  r=$(rc "${FR[@]}" "$APP" "$FIRST" -o "$S/og/foreign.gba")
  if [ "$r" = 8 ] && cmp -s "$S/og/foreign.gba" "$S/og/foreign.ref"; then pass out_foreign_kept; else fail out_foreign_kept "rc=$r or OUT changed"; fi
  cp "$CLEAN" "$S/og/fusedold.gba"; printf 'Z' >> "$S/og/fusedold.gba"
  r=$(rc "${FR[@]}" "$APP" "$FIRST" -o "$S/og/fusedold.gba")
  if [ "$r" = 8 ]; then pass out_damaged_fused_kept; else fail out_damaged_fused_kept "rc=$r"; fi
  cp "$CLEAN" "$S/og/fused.gba"
  r=$(rc "${FR[@]}" "$APP" "$FIRST" -o "$S/og/fused.gba")
  if [ "$r" = 0 ] && cmp -s "$S/og/fused.gba" "$CLEAN"; then pass out_fused_replaced; else fail out_fused_replaced "rc=$r or output differs"; fi
  mkdir -p "$S/db"; cp "$APP" "$S/db/PokeLinkSim-artless.gba"
  r=$(rc "${FR[@]}" "$S/db/PokeLinkSim-artless.gba" "$FIRST")
  if [ "$r" = 0 ] && cmp -s "$S/db/PokeLinkSim.gba" "$CLEAN"; then pass default_out_beside_input; else fail default_out_beside_input "rc=$r or output differs"; fi
  rm -rf "$S/og" "$S/db"
  # m1: an input named *.partial.gba must not be eaten by the temp name of -o X.gba
  mkdir -p "$S/pp"; cp "$APP" "$S/pp/p.partial.gba"; cp "$FIRST" "$S/pp/r.partial.gba"
  r=$(rc "${FR[@]}" "$S/pp/p.partial.gba" "$FIRST" -o "$S/pp/p.gba")
  r2=$(rc "${FR[@]}" "$APP" "$S/pp/r.partial.gba" -o "$S/pp/r.gba")
  if [ "$r" = 1 ] && [ "$r2" = 1 ] && cmp -s "$S/pp/p.partial.gba" "$APP" && cmp -s "$S/pp/r.partial.gba" "$FIRST" && [ ! -e "$S/pp/p.gba" ]; then pass partial_name_input_refused; else fail partial_name_input_refused "rc=$r/$r2 or an input changed"; fi
  # m4: a failed verify keeps the previous good output and leaves no partial
  mkdir -p "$S/v"; cp "$CLEAN" "$S/v/o.gba"
  r=$(PLS_FUSE_TEST_CORRUPT=1 rc "${FR[@]}" "$APP" "$FIRST" -o "$S/v/o.gba")
  if [ "$r" != 0 ] && cmp -s "$S/v/o.gba" "$CLEAN" && [ "$(ls "$S/v")" = "o.gba" ]; then pass failed_verify_keeps_old_output; else fail failed_verify_keeps_old_output "rc=$r or old output lost/partial left"; fi
  # a failed write leaves no partial and no output
  mkdir -p "$S/w"
  r=$(PLS_FUSE_TEST_FAIL_WRITE=1 rc "${FR[@]}" "$APP" "$FIRST" -o "$S/w/o.gba")
  if [ "$r" != 0 ] && [ -z "$(ls -A "$S/w")" ]; then pass write_failure_leaves_no_partial; else fail write_failure_leaves_no_partial "rc=$r left: $(ls "$S/w")"; fi
  # --check refuses a damaged tail pad
  cp "$CLEAN" "$S/tail.gba"; printf '\x00' | dd of="$S/tail.gba" bs=1 seek=$(( $(wc -c < "$S/tail.gba") - 1 )) conv=notrunc 2>/dev/null
  r=$(rc "${FR[@]}" --check "$S/tail.gba"); [ "$r" != 0 ] && pass check_rejects_bad_tail_pad || fail check_rejects_bad_tail_pad "rc=$r"
  r=$(rc "${FR[@]}" --check "$CLEAN"); [ "$r" = 0 ] && pass check_accepts_clean_fuse || fail check_accepts_clean_fuse "rc=$r"
  rm -f "$S/tail.gba"
else
  [ "$REQ" = 1 ] && fail rom_cases "no ROM found in PLS_ROM_DIR" || echo "SKIP ROM-based cases"
fi

# no ROM needed
cp "$APP" "$S/idem.gba"; "${ST[@]}" "$S/idem.gba"; cmp -s "$S/idem.gba" "$APP" && pass stamp_is_idempotent || fail stamp_is_idempotent "second stamp changed the file"
mut double "$APP" "$S/dbl.gba"; r=$(rc "${ST[@]}" "$S/dbl.gba"); [ "$r" != 0 ] && pass doubled_magic_fails_stamp || fail doubled_magic_fails_stamp "rc=$r"
r=$(rc "${FR[@]}" --check "$APP"); [ "$r" = 0 ] && "${FR[@]}" --check "$APP" | grep -qx 'not fused, record found once, stamp ok' \
  && pass check_unfused_line || fail check_unfused_line "rc=$r or wrong line"
r=$(rc "${FR[@]}" --tables-from "$ROOT/source/rom_map.c"); [ "$r" = 0 ] && pass drift_guard_matches || fail drift_guard_matches "rc=$r"
sed 's/{ "AXVE", 1,/{ "AXVE", 7,/' "$ROOT/source/rom_map.c" > "$S/rom_map_drift.c"
r=$(rc "${FR[@]}" --tables-from "$S/rom_map_drift.c"); [ "$r" != 0 ] && pass drift_guard_catches_drift || fail drift_guard_catches_drift "rc=$r"
mkdir "$S/kd"; cp "$ROOT/source/rom_map.c" "$S/kd/rom_map.c"
sed '20s/, 0x/, /' "$ROOT/source/rom_known.c" > "$S/kd/rom_known.c"   # the first row's CRC literal no longer parses
r=$(rc "${FR[@]}" --tables-from "$S/kd/rom_map.c"); [ "$r" != 0 ] && pass drift_known_row_dropped || fail drift_known_row_dropped "rc=$r"
cd "$ROOT"
if git check-ignore -q x.partial.gba && git check-ignore -q x.gba.tmp && git check-ignore -q a.vram \
   && git check-ignore -q a.oam && git check-ignore -q a.pal; then pass gitignore_covers_fuse_temp_files
else fail gitignore_covers_fuse_temp_files "a fuse temp pattern is not ignored"; fi

# every real ROM: script == C, same CRC, --check ok
N=0
for g in Emerald Ruby Sapphire FireRed LeafGreen; do
  rom="$RD/$g.gba"; ok=1; name="rom_$g"
  if [ ! -f "$rom" ]; then
    if [ "$REQ" = 1 ]; then fail "$name" "ROM missing"; else echo "SKIP $name"; fi
    continue
  fi
  pyout=$("${FR[@]}" "$APP" "$rom" -o "$S/py.gba" 2>/dev/null) || ok=0
  cout=$("$BIN/fuse_host" "$APP" "$rom" "$S/c.gba" 2>/dev/null) || ok=0
  [ "$ok" = 1 ] && cmp -s "$S/py.gba" "$S/c.gba" || ok=0
  [ "$ok" = 1 ] && [ "$(echo "$pyout" | grep '^CRC32:')" = "$cout" ] || ok=0
  [ "$ok" = 1 ] && "${FR[@]}" --check "$S/py.gba" >/dev/null 2>&1 || ok=0
  rm -f "$S/py.gba" "$S/c.gba"
  if [ "$ok" = 1 ]; then pass "$name"; N=$((N+1)); else fail "$name" "script/host output, CRC or --check differ"; fi
done
echo "CASES $PASS/$TOTAL"
echo "ROMS $N/5"
[ "$FAILS" = 0 ] || exit 1
if [ "$REQ" = 1 ] && [ "$N" != 5 ]; then exit 1; fi
exit 0
