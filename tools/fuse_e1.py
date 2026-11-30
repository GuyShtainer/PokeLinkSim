#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""fuse_e1.py -- E1 "same picture" for the fused reader (fuse plan section 7), all 5 games.

    fuse_e1.py --out DIR            (env: PLS_ROM_DIR, VSD_MGBA_VENDOR; needs PokeLinkSim-vsd.{gba,elf},
                                     the card templates from `MK_CARD_FUSE=1 tools/mk_card.sh`)

Per game G: (a) PokeLinkSim-vsd.gba + card-rom-G-noanim  vs  (b) the script-fused vsd image + card-noanim,
both walking E1_STEPS; VRAM/OAM/palette dumps of the box view and the summary must be byte-equal. The crossing
frame (anim on, until g_tanim_t >= 128): OAM entries 0..1, OBJ VRAM 0x14000..0x18000, OBJ palette, bitmap.
(c) fused G + a card naming ANOTHER game == (b). (d) fused G with the tail pad zeroed == (b).
Planted-red: (b) against the artless no-art run must DIFFER for every game, else E1 is vacuous (exit 2).
Prints "GAMES n/5" last. Fused images, card copies and dumps live under --out only (never in the repo);
fused images and card copies are deleted as soon as each run ends. Writes no ROM-derived value anywhere.
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(HERE))
from pls_trade_chain import GAMES, E1_STEPS, SETTINGS_STEPS, CROSS_STEPS  # noqa: E402

VSD_GBA, VSD_ELF = ROOT / "PokeLinkSim-vsd.gba", ROOT / "PokeLinkSim-vsd.elf"
TAIL_PAD = 0x2400
CROSS_PARTS = (("oam", "oam", 0, 16), ("obj-vram", "vram", 0x14000, 0x18000),
               ("obj-pal", "pal", 0x200, 0x400), ("bitmap", "vram", 0, 0x12C00))


def chain(rom: Path, card: str, steps: str, out: Path, elf: "Path | None" = None) -> None:
    """One pls_trade_chain.py run; removes the card copy afterwards (they are 32-64 MB)."""
    cmd = [sys.executable, str(HERE / "pls_trade_chain.py"), "--rom", str(rom), "--card", card,
           "--out", str(out), "--steps", steps]
    if elf:
        cmd += ["--elf", str(elf)]
    res = subprocess.run(cmd, capture_output=True, text=True)
    for leftover in ("card.img", "card.img.pre"):
        (out / leftover).unlink(missing_ok=True)
    if res.returncode:
        raise SystemExit(f"chain failed ({card} {rom.name}): {res.stdout[-400:]}{res.stderr[-400:]}")


def part(d: Path, name: str, ext: str, lo: int = 0, hi: "int | None" = None) -> bytes:
    return (d / f"{name}.{ext}").read_bytes()[lo:hi]


def same_screen(x: Path, y: Path, name: str) -> bool:
    return all(part(x, name, e) == part(y, name, e) for e in ("vram", "oam", "pal"))


def same_cross(x: Path, y: Path) -> dict[str, bool]:
    return {label: part(x, "cross", e, lo, hi) == part(y, "cross", e, lo, hi) for label, e, lo, hi in CROSS_PARTS}


def portrait_px(d: Path) -> int:
    """Pixels in the 64x64 portrait rect (x6..69, y25..88) of d/box.vram that are not the two checker colours.
    509 review F2: without this, a panel that never draws its portrait still passed E1 (a and b both lacked it)."""
    v = (d / "box.vram").read_bytes()
    chk = {23 | 23 << 5 | 25 << 10, 28 | 28 << 5 | 30 << 10}
    return sum(1 for y in range(25, 89) for x in range(6, 70)
               if int.from_bytes(v[(y * 240 + x) * 2:(y * 240 + x) * 2 + 2], "little") & 0x7FFF not in chk)


def run_game(g: str, base: Path, rom_dir: Path, other: str, nofuse: Path) -> dict:
    """All E1 runs for game g; returns the verdict dict."""
    w = base / g
    fused, padded = w / "fused.gba", w / "padded.gba"
    w.mkdir(parents=True, exist_ok=True)
    res = subprocess.run([sys.executable, "-I", str(ROOT / "tools/fuse_rom.py"), str(VSD_GBA),
                          str(rom_dir / f"{g}.gba"), "-o", str(fused)], capture_output=True, text=True)
    if res.returncode:
        raise SystemExit(f"{g}: fuse_rom failed: {res.stdout[-300:]}{res.stderr[-300:]}")
    blob = bytearray(fused.read_bytes())
    blob[-TAIL_PAD:] = bytes(TAIL_PAD)
    padded.write_bytes(bytes(blob))
    try:
        jobs = [
            (VSD_GBA, f"card-rom-{g}-noanim", E1_STEPS, w / "a", None),
            (fused, "card-noanim", E1_STEPS, w / "b", VSD_ELF),
            (VSD_GBA, f"card-rom-{g}", CROSS_STEPS, w / "a-cross", None),
            (fused, "card", CROSS_STEPS, w / "b-cross", VSD_ELF),
            (fused, f"card-rom-{other}-noanim", E1_STEPS, w / "c", VSD_ELF),
            (padded, "card-noanim", E1_STEPS, w / "d", VSD_ELF),
            (VSD_GBA, f"card-rom-{g}-noanim", SETTINGS_STEPS, w / "a-set", None),
            (fused, "card-noanim", SETTINGS_STEPS, w / "b-set", VSD_ELF),
        ]
        with ThreadPoolExecutor(max_workers=4) as pool:
            list(pool.map(lambda j: chain(*j), jobs))
    finally:
        fused.unlink(missing_ok=True)
        padded.unlink(missing_ok=True)
    a, b = w / "a", w / "b"
    cross = same_cross(w / "a-cross", w / "b-cross")
    v = {
        "box": same_screen(a, b, "box"), "sum": same_screen(a, b, "sum"), "cross": cross,
        "c": same_screen(w / "c", b, "box") and same_screen(w / "c", b, "sum"),
        "d": same_screen(w / "d", b, "box") and same_screen(w / "d", b, "sum"),
        "red_box": not same_screen(b, nofuse, "box"), "red_sum": not same_screen(b, nofuse, "sum"),
        "portrait": portrait_px(b) >= 400 and portrait_px(a) >= 400,   # min seen 935; "(no art)" text is 71
    }
    v["pass"] = (v["box"] and v["sum"] and all(cross.values()) and v["c"] and v["d"] and v["portrait"])
    return v


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()
    rom_dir = Path(os.environ.get("PLS_ROM_DIR", "/Users/guyshtainer/VSCodeProjects/gba-toolkit/roms"))
    missing = [g for g in GAMES if not (rom_dir / f"{g}.gba").is_file()]
    if missing:
        print(f"E1: missing ROMs {missing} (PLS_FUSE_REQUIRE: FAIL)")
        return 1
    args.out.mkdir(parents=True, exist_ok=True)
    nofuse = args.out / "nofuse"
    nofuse.mkdir(exist_ok=True)
    chain(VSD_GBA, "card-noanim", E1_STEPS, nofuse)       # the planted-red reference: artless, no art
    good, vacuous = 0, []
    for i, g in enumerate(GAMES):
        v = run_game(g, args.out, rom_dir, GAMES[(i + 1) % len(GAMES)], nofuse)
        cr = " ".join(f"{k}={'eq' if ok else 'DIFF'}" for k, ok in v["cross"].items())
        print(f"E1 {g}: box={'eq' if v['box'] else 'DIFF'} sum={'eq' if v['sum'] else 'DIFF'} cross[{cr}] "
              f"other-card={'eq' if v['c'] else 'DIFF'} tail-pad={'eq' if v['d'] else 'DIFF'} "
              f"planted-red(b!=no-art) box={'ok' if v['red_box'] else 'EQUAL'} sum={'ok' if v['red_sum'] else 'EQUAL'} "
              f"portrait={'ok' if v['portrait'] else 'MISSING'}")
        good += v["pass"]
        if not (v["red_box"] and v["red_sum"]):
            vacuous.append(g)
    if vacuous:
        print(f"PLANTED-RED FAIL: fused dumps equal the artless no-art dumps for {vacuous}: E1 is vacuous")
        return 2
    print(f"GAMES {good}/5")
    return 0 if good == 5 else 1


if __name__ == "__main__":
    sys.exit(main())
