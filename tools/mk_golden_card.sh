#!/bin/sh
# The host_sf n=1/3/6 outputs for the CARD's own saves (roms/Emerald.sav + roms/FireRed.sav; the
# fixtures differ from them on the Emerald side), so the gate can byte-compare BOTH sides of the
# baseline trade. Output: $HOME/.cache/pokelinksim-vsd/golden-card/n<N>_{A,B}.sav
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ROM_DIR="${PLS_ROM_DIR:-/Users/guyshtainer/VSCodeProjects/gba-toolkit/roms}"
OUT="$HOME/.cache/pokelinksim-vsd/golden-card"
T="$(mktemp -d "${TMPDIR:-/tmp}/golden-card.XXXXXX")"
trap 'rm -rf "${T:?}"' EXIT
cp "$ROM_DIR/Emerald.sav"  "$T/POKEMON_EMER_BPEE00.sav"
cp "$ROM_DIR/FireRed.sav"  "$T/POKEMON_FIRE_BPRE01.sav"
# Build in a private dir and publish only after the pin passes (a failing pin must leave no golden behind).
mkdir -p "$T/out"
PLS_SF_CARD=1 PLS_SF_REQUIRE=1 PLS_FIXTURES="$T" PLS_SF_OUT="$T/out" sh "$ROOT/tools/build_sf_host.sh" >/dev/null
# Pin the A side: a different tree or card must not silently redefine "golden".
echo "919579654d379c1a0888c380179e09ba8789905d82fabe024938e447e9f59366  $T/out/n1_A.sav" | shasum -a 256 -c - >&2
rm -rf "${OUT:?}"; mkdir -p "$OUT"
cp "$T"/out/* "$OUT/"
ls "$OUT"
