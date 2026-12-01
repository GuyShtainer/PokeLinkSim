#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""fuse_f4.py -- F4 proofs for the fuse feature (plan: F4 steps 2 and 3 and the planted-reds).

    fuse_f4.py --out DIR     (env: PLS_ROM_DIR, VSD_MGBA_VENDOR; needs PokeLinkSim-artless.gba, PokeLinkSim-vsd.gba)

(1) `fuse_rom.py --check` exits 0 on every real artifact: the stock artless image, the vsd image, a fused one.
(2) The stock artless image fused with Emerald boots in mGBA to a non-flat UI frame (no virtual card: it proves
    the record does not break boot, nothing more). The shot goes to DIR/boot-fused.png.
(3) Planted-red: --check on scratch copies of the fused file with one byte flipped in (a) the app's code,
    (b) the record's size field, (c) the tail pad must each exit non-zero. A flip inside the embedded ROM
    is NOT detectable by --check, by design (no ROM checksum in the record).
Prints "F4 CHECK n/n", "F4 BOOT ok", "F4 PLANTED-RED n/3". The fused scratch copy is deleted before exit and
no ROM-derived value is printed. Exit 0 only when everything holds.
"""
from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(HERE))
import fuse_rom  # noqa: E402
from vsd_run import load_mgba  # noqa: E402

FUSE = HERE / "fuse_rom.py"
BOOT_FRAMES = 900


def run_fuse(*args: str) -> subprocess.CompletedProcess:
    """fuse_rom.py in isolated mode; output captured (the success text carries the user's own file CRC)."""
    return subprocess.run([sys.executable, "-I", str(FUSE), *args], capture_output=True, text=True)


def boot_shot(image: Path, shot: Path) -> bool:
    """Boots `image` in mGBA for BOOT_FRAMES without any virtual card; saves a PNG; True if the frame is not flat."""
    core_mod, image_mod = load_mgba()
    core = core_mod.load_path(str(image))
    if core is None:
        return False
    screen = image_mod.Image(*core.desired_video_dimensions())
    core.set_video_buffer(screen)
    core.reset()
    for _ in range(BOOT_FRAMES):
        core.run_frame()
    pic = screen.to_pil().convert("RGB")
    lo, hi = pic.convert("L").getextrema()
    shot.parent.mkdir(parents=True, exist_ok=True)
    pic.save(shot)
    return lo != hi


def flip(src: Path, dst: Path, offset: int) -> None:
    """Copy src to dst with the byte at `offset` (negative: from the end) inverted."""
    blob = bytearray(src.read_bytes())
    blob[offset] ^= 0xFF
    dst.write_bytes(bytes(blob))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()
    rom_dir = Path(os.environ.get("PLS_ROM_DIR", "/Users/guyshtainer/VSCodeProjects/gba-toolkit/roms"))
    emerald = rom_dir / "Emerald.gba"
    app, vsd = ROOT / "PokeLinkSim-artless.gba", ROOT / "PokeLinkSim-vsd.gba"
    if not emerald.is_file():
        print("F4: missing Emerald.gba (PLS_FUSE_REQUIRE: FAIL)")
        return 1
    args.out.mkdir(parents=True, exist_ok=True)
    fused = args.out / "fused.gba"
    mut = args.out / "mutant.gba"
    ok = True
    try:
        res = run_fuse(str(app), str(emerald), "-o", str(fused))
        if res.returncode:
            print(f"F4: fuse failed: {res.stderr[-300:]}")
            return 1
        good = 0
        for label, path in (("artless", app), ("vsd", vsd), ("fused", fused)):
            r = run_fuse("--check", str(path))
            print(f"F4 check {label}: exit {r.returncode}")
            good += r.returncode == 0
        print(f"F4 CHECK {good}/3")
        ok &= good == 3
        booted = boot_shot(fused, args.out / "boot-fused.png")
        print(f"F4 BOOT {'ok' if booted else 'FLAT FRAME'}")
        ok &= booted
        rec = fuse_rom.find_records(fused.read_bytes())[0]
        planted = (("app code", 0x1000), ("record size", rec + 12), ("tail pad", -5))
        reds = 0
        for label, off in planted:
            flip(fused, mut, off)
            r = run_fuse("--check", str(mut))
            print(f"F4 planted-red {label}: exit {r.returncode}")
            reds += r.returncode != 0
        mut.unlink(missing_ok=True)
        print(f"F4 PLANTED-RED {reds}/3")
        ok &= reds == 3
    finally:
        fused.unlink(missing_ok=True)
        mut.unlink(missing_ok=True)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
