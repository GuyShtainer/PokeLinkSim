#!/bin/sh
# Builds the durable virtual-SD card templates the Trade UI v2 chains run on.
#   tools/mk_card.sh
# Output (never under /tmp, a reboot wipes it): $HOME/.cache/pokelinksim-vsd/
#   card.img      /pokelinksim, /saves (Emerald FireRed Ruby), /saves2 (LeafGreen)
#   card-evo.img  card.img with Emerald box1.0 = Kadabra and FireRed box1.1 = Machoke
#   card-rom.img  card.img plus /roms/Emerald.gba and art_rom=/roms/Emerald.gba
#   card-noanim.img  card.img with anim=0
#   MK_CARD_FUSE=1 also: card-rom-<G>.img / card-rom-<G>-noanim.img for the 5 games (32 MB each;
#                 /roms/<G>.gba, art_rom=/roms/<G>.gba; all 5 ROMs required, else exit 1)
#   golden-sf/    the host_sf n=1/3/6 outputs (needs $PLS_FIXTURES)
#   golden-card/ the same on the card's own Emerald.sav + FireRed.sav (tools/mk_golden_card.sh)
# Saves are COPIED from $PLS_ROM_DIR, never modified there. Directory order inside every
# image is name-sorted (tools/host_walk.c) and every file has the ramdisk's fixed
# timestamp, so the app's newest-first stable sort keeps that order. Idempotent: every
# run rebuilds from scratch and the SHA-256s are identical. Prints each image's SHA-256
# and `vsd_img ls` of /, /saves and /saves2.
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ROM_DIR="${PLS_ROM_DIR:-/Users/guyshtainer/VSCodeProjects/gba-toolkit/roms}"
CACHE="$HOME/.cache/pokelinksim-vsd"
VI="${VSD_IMG_BIN:-/tmp/vsd_img}"
SIZE_MB=64

for f in Emerald.sav FireRed.sav Ruby.sav LeafGreen.sav Emerald.gba; do
  [ -f "$ROM_DIR/$f" ] || { echo "mk_card: missing $ROM_DIR/$f" >&2; exit 1; }
done

if [ ! -x "$VI" ] || [ "$ROOT/tools/vsd_img.c" -nt "$VI" ] || [ "$ROOT/tools/host_walk.c" -nt "$VI" ]; then
  sh "$ROOT/tools/build_vsd_host.sh" >/dev/null
fi
if ! "$VI" 2>&1 | grep -q ' ls IMG'; then echo "mk_card: $VI lacks the ls subcommand" >&2; exit 1; fi

GAMES5="Emerald Ruby Sapphire FireRed LeafGreen"
if [ "${MK_CARD_FUSE:-0}" = 1 ]; then
  for g in $GAMES5; do
    [ -f "$ROM_DIR/$g.gba" ] || { echo "mk_card: MK_CARD_FUSE=1 needs $ROM_DIR/$g.gba" >&2; exit 1; }
  done
fi

mkdir -p "$CACHE"
WORK="$CACHE/work"
rm -rf "${WORK:?}"
mkdir -p "$WORK/tpl/saves" "$WORK/tpl/saves2" "$WORK/tpl/pokelinksim"
cp "$ROM_DIR/Emerald.sav" "$ROM_DIR/FireRed.sav" "$ROM_DIR/Ruby.sav" "$WORK/tpl/saves/"
cp "$ROM_DIR/LeafGreen.sav" "$WORK/tpl/saves2/"
printf 'last_dir=/saves\n' > "$WORK/tpl/pokelinksim/settings.ini"

# card-evo: the two evolved saves replace Emerald/FireRed.
EVO="${MK_EVO_BIN:-/tmp/mk_evo_fixture}"
if [ ! -x "$EVO" ] || [ "$ROOT/tools/mk_evo_fixture.c" -nt "$EVO" ]; then
  (cd "$ROOT" && cc -O1 -Wall -Wextra -Werror -Isource -DTP_HOST tools/mk_evo_fixture.c \
    source/gen3_save.c source/gen3_mon.c source/gen3_box.c source/trade.c source/data_tables.c \
    source/gen3_names.c -o "$EVO")
fi
cp -R "$WORK/tpl" "$WORK/tpl-evo"
"$EVO" "$ROM_DIR/Emerald.sav" "$ROM_DIR/FireRed.sav" "$WORK/tpl-evo/saves/Emerald.sav" "$WORK/tpl-evo/saves/FireRed.sav"

# card-rom: plus the registered art ROM.
cp -R "$WORK/tpl" "$WORK/tpl-rom"
mkdir -p "$WORK/tpl-rom/roms"
cp "$ROM_DIR/Emerald.gba" "$WORK/tpl-rom/roms/"
printf 'last_dir=/saves\nart_rom=/roms/Emerald.gba\n' > "$WORK/tpl-rom/pokelinksim/settings.ini"

# card-noanim: card with the animations off.
cp -R "$WORK/tpl" "$WORK/tpl-noanim"
printf 'last_dir=/saves\nanim=0\n' > "$WORK/tpl-noanim/pokelinksim/settings.ini"

"$VI" mkimg "$CACHE/card.img" "$SIZE_MB" "$WORK/tpl" pokelinksim
"$VI" mkimg "$CACHE/card-noanim.img" "$SIZE_MB" "$WORK/tpl-noanim" pokelinksim
"$VI" mkimg "$CACHE/card-evo.img" "$SIZE_MB" "$WORK/tpl-evo" pokelinksim
"$VI" mkimg "$CACHE/card-rom.img" "$SIZE_MB" "$WORK/tpl-rom" pokelinksim
# card-rom-<G>[-noanim]: the fuse proofs' SD-side cards, one per game (art ROM = that game).
if [ "${MK_CARD_FUSE:-0}" = 1 ]; then
  for g in $GAMES5; do
    for sfx in "" "-noanim"; do
      d="$WORK/tpl-rom-$g$sfx"
      cp -R "$WORK/tpl" "$d"
      mkdir -p "$d/roms"
      cp "$ROM_DIR/$g.gba" "$d/roms/"
      printf 'last_dir=/saves\nart_rom=/roms/%s.gba\n' "$g" > "$d/pokelinksim/settings.ini"
      [ -n "$sfx" ] && printf 'anim=0\n' >> "$d/pokelinksim/settings.ini"
      "$VI" mkimg "$CACHE/card-rom-$g$sfx.img" 32 "$d" pokelinksim
    done
  done
fi
rm -rf "${WORK:?}"

# The golden n=1/3/6 outputs of host_sf (when the fixtures are around).
FIX="${PLS_FIXTURES:-$ROOT/tests/fixtures}"
if [ -f "$FIX/POKEMON_EMER_BPEE00.sav" ] && [ -f "$FIX/POKEMON_FIRE_BPRE01.sav" ]; then
  rm -rf "${CACHE:?}/golden-sf"
  mkdir -p "$CACHE/golden-sf"
  PLS_FIXTURES="$FIX" PLS_SF_OUT="$CACHE/golden-sf" sh "$ROOT/tools/build_sf_host.sh" >/dev/null
  ls "$CACHE/golden-sf"
else
  echo "mk_card: no fixtures in $FIX, golden-sf not refreshed"
fi

sh "$ROOT/tools/mk_golden_card.sh"   # golden-card/: the same trade on the card's own saves

for c in card card-evo card-rom card-noanim; do
  echo "== $c.img sha256 $(shasum -a 256 "$CACHE/$c.img" | cut -d' ' -f1)"
  for d in / /saves /saves2; do
    echo "-- $c ls $d"
    "$VI" ls "$CACHE/$c.img" "$d"
  done
done
