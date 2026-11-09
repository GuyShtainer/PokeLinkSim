#!/bin/sh
# Host test: sav_check --info-hex on the committed fixtures must match the committed
# expected Gen3SaveInfo bytes (parse equivalence), every fixture must pass the full
# check, and a flipped data byte must fail it.   Run from anywhere: sh tests/sav_parse_equiv.sh
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
cd "$ROOT"
# The fixtures are real saves and are gitignored (*.sav); the expected hex is derived from
# them, so it is not committed either. Without them this test is skipped, not failed.
set -- tests/fixtures/*.sav
if [ ! -f "$1" ] || [ ! -d tests/fixtures/info_hex ]; then
  echo "sav_parse_equiv: SKIPPED (no local fixtures / info_hex expectations)"; exit 0
fi
cc -O1 -Wall -Wextra -Werror -Isource -DTP_HOST tools/sav_check.c source/gen3_save.c \
  source/gen3_mon.c source/gen3_box.c source/trade.c source/data_tables.c \
  source/gen3_names.c -o "$TMP/sav_check"
fail=0
for sav in tests/fixtures/*.sav; do
  name="$(basename "$sav" .sav)"
  "$TMP/sav_check" --info-hex "$sav" | cmp -s - "tests/fixtures/info_hex/$name.hex" \
    || { echo "FAIL info-hex $name"; fail=1; }
  "$TMP/sav_check" "$sav" >/dev/null || { echo "FAIL full check $name"; fail=1; }
  # Flip one bit of a mid-section byte in slot 0 and slot 1: must be rejected.
  for off in 4100 61600; do
    cp "$sav" "$TMP/m.sav"
    byte="$(od -An -tu1 -j "$off" -N1 "$sav" | tr -d ' ')"
    printf "$(printf '\\%03o' $(( byte ^ 1 )))" | dd of="$TMP/m.sav" bs=1 seek="$off" conv=notrunc 2>/dev/null
    if "$TMP/sav_check" "$TMP/m.sav" >/dev/null; then echo "FAIL mutant @$off accepted $name"; fail=1; fi
  done
done
[ "$fail" -eq 0 ] && echo "sav_parse_equiv: 3 fixtures ok, 6 mutants rejected" || exit 1
