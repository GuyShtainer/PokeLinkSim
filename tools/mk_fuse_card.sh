#!/bin/sh
# Builds ONE virtual card for the on-cart fuse proofs (E2/E2b/E3/E4, shots), to the path OUT.
#   tools/mk_fuse_card.sh OUT GAME [MB] [--pat] [--app CARDPATH] [--recent LINE|--no-recent] [--old FILE]
#     GAME         Emerald Ruby Sapphire FireRed LeafGreen: /roms/GAME.gba is the Art ROM (settings.ini)
#     MB           image size, default 64 (a fuse needs ROM + a same-size temp file free)
#     --pat        also put a 16-byte /PATCH/PokeLinkSim.pat (the add-on cache E2/E3 watch) and an
#                  untouchable /PATCH/PokeLinkSim-artless.pat
#     --app P      where the running artless file sits on the card (default /gba/PokeLinkSim-artless.gba, deliberately not APP_DIR)
#     --recent L   first line of /SAVER/Recently play.txt (default: the app path), then two older lines;
#                  --no-recent omits the file
#     --flip       flip one byte (outside the header) of the card's copy of the game: not an exact dump
#     --old FILE   copy FILE to <folder of the app>/PokeLinkSim.gba (the "replace the old output" case)
# The app file is $APP_GBA (default PokeLinkSim-vsd.gba beside this repo's root, the stamped vsd build).
# ROMs are copied from $PLS_ROM_DIR, never modified. Nothing ROM-derived is printed.
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ROM_DIR="${PLS_ROM_DIR:-/Users/guyshtainer/VSCodeProjects/gba-toolkit/roms}"
VI="${VSD_IMG_BIN:-/tmp/vsd_img}"
APP_GBA="${APP_GBA:-$ROOT/PokeLinkSim-vsd.gba}"
[ $# -ge 2 ] || { echo "usage: mk_fuse_card.sh OUT GAME [MB] [--pat] [--app P] [--recent L|--no-recent] [--old F]" >&2; exit 2; }
OUT="$1"; GAME="$2"; shift 2
MB=64
case "${1:-}" in ''|--*) ;; *) MB="$1"; shift ;; esac
FLIP=0; PAT=0; APP="/gba/PokeLinkSim-artless.gba"; RECENT=""; HAVE_RECENT=1; OLD=""
while [ $# -gt 0 ]; do
  case "$1" in
    --pat) PAT=1 ;;
    --app) APP="$2"; shift ;;
    --recent) RECENT="$2"; shift ;;
    --no-recent) HAVE_RECENT=0 ;;
    --flip) FLIP=1 ;;
    --old) OLD="$2"; shift ;;
    *) echo "mk_fuse_card: unknown option $1" >&2; exit 2 ;;
  esac
  shift
done
[ -n "$RECENT" ] || RECENT="$APP"
for f in "$ROM_DIR/$GAME.gba" "$ROM_DIR/Emerald.sav" "$APP_GBA"; do
  [ -f "$f" ] || { echo "mk_fuse_card: missing $f" >&2; exit 1; }
done
[ -z "$OLD" ] || [ -f "$OLD" ] || { echo "mk_fuse_card: missing --old $OLD" >&2; exit 1; }
if [ ! -x "$VI" ] || [ "$ROOT/tools/vsd_img.c" -nt "$VI" ] || [ "$ROOT/tools/host_walk.c" -nt "$VI" ]; then
  sh "$ROOT/tools/build_vsd_host.sh" >/dev/null
fi
T="$(mktemp -d "${TMPDIR:-/tmp}/mkfusecard.XXXXXX")"
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/saves" "$T/pokelinksim" "$T/roms"
cp "$ROM_DIR/Emerald.sav" "$T/saves/"
cp "$ROM_DIR/$GAME.gba" "$T/roms/"
[ "$FLIP" = 0 ] || printf '\132' | dd of="$T/roms/$GAME.gba" bs=1 seek=4194304 conv=notrunc 2>/dev/null
printf 'last_dir=/saves\nart_rom=/roms/%s.gba\nanim=0\n' "$GAME" > "$T/pokelinksim/settings.ini"
AD="$(dirname "$APP")"
[ "$AD" = "/" ] || mkdir -p "$T$AD"
cp "$APP_GBA" "$T$APP"
if [ "$HAVE_RECENT" = 1 ]; then
  mkdir -p "$T/SAVER"
  printf '%s\r\n/roms/old1.gba\r\n/roms/old2.gba\r\n' "$RECENT" > "$T/SAVER/Recently play.txt"
fi
if [ "$PAT" = 1 ]; then mkdir -p "$T/PATCH"; printf 'cache-0123456789\n' | head -c 16 > "$T/PATCH/PokeLinkSim.pat"; printf 'keep-0123456789\n' | head -c 16 > "$T/PATCH/PokeLinkSim-artless.pat"; fi
[ -z "$OLD" ] || cp "$OLD" "$T${AD%/}/PokeLinkSim.gba"
"$VI" mkimg "$OUT" "$MB" "$T" pokelinksim
echo "mk_fuse_card: $OUT ($GAME, ${MB} MB, app $APP)"
