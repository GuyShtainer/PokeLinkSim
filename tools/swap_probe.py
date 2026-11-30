#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Guy Shtainer
"""swap_probe.py -- the ROM pose-swap gate (L7 review F1).

Runs the probe image (built with -DPLS_SWAP_PROBE) on card-rom through the S3 trade picker's
box 5 (30 icons) and asserts:
  A1  sum(s_cache_ok) == 30
  A2  after w4800 every pls_probe_vc value is >= 160 (the swap pass returned inside vblank)
  A3  when s_pose flips, one frame later all 30 s_frame_shown[s] == s_pose (the pump drained the odd half)
  A4  after a poke at s_cache+15360 (the canary), s_cache is 0 within 70 frames
Prints one PASS/FAIL line per assertion; exit 1 when any fails.

    /usr/local/bin/python3 tools/swap_probe.py --rom PokeLinkSim-probe.gba --out DIR
"""
from __future__ import annotations

import argparse
import shutil
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from vsd_run import Runner, RunnerError  # noqa: E402
import pls_trade_chain as chain  # noqa: E402

# Menu > Trade > Emerald > FireRed > S2 > add pair > L,L,L = box 5 (30 icons) in the S3 picker.
STEPS = ("w240,@menu,DOWN,A,w120,DOWN,A,w30,DOWN,A,w30,START,w30,A,w120,"
         "L,w20,L,w20,L,w30")
VBLANK_MIN = 160
CANARY_OFF = 30 * 512
IDLE_TOTAL = 4800


def check(runner: Runner) -> list[tuple[str, bool, str]]:
    """Returns [(id, ok, detail)] for A1..A4."""
    res: list[tuple[str, bool, str]] = []
    ok_n = sum(runner.peek_u8("s_cache_ok", i) for i in range(30))
    res.append(("A1 cache_ok==30", ok_n == 30, f"sum={ok_n}"))
    # A3: frame by frame; a flip at frame t must be fully drained at t+1.
    flips, bad, prev, ran = 0, [], runner.peek_u8("s_pose"), 0
    for _ in range(300):
        runner.run(1); ran += 1
        pose = runner.peek_u8("s_pose")
        if pose != prev:
            flips += 1
            runner.run(1); ran += 1
            shown = [runner.peek_u8("s_frame_shown", i) for i in range(30)]
            pose = runner.peek_u8("s_pose")
            wrong = [i for i, v in enumerate(shown) if v != pose]
            if wrong:
                bad.append(f"flip {flips}: slots {wrong} != pose {pose}")
        prev = pose
    res.append(("A3 pump drains 30/30 one frame after a flip", flips >= 3 and not bad,
                f"flips={flips} {'; '.join(bad[:2])}"))
    runner.run(IDLE_TOTAL - ran)
    n = runner.peek_u32("pls_probe_n")
    vc = [runner.peek_u8("pls_probe_vc", i) for i in range(min(n, 256))]
    low = [v for v in vc if v < VBLANK_MIN]
    res.append(("A2 vblank returns >= 160", len(vc) >= 200 and not low,
                f"n={n} min={min(vc) if vc else None} max={max(vc) if vc else None} under={len(low)}"))
    base = runner.peek_u32("s_cache")
    runner.core.memory.u32.raw_write(base + CANARY_OFF, 0xDEADBEEF)
    zero = 0
    for k in range(70):
        runner.run(1)
        if runner.peek_u32("s_cache") == 0:
            zero = k + 1
            break
    res.append(("A4 canary poke zeroes s_cache <= 70 frames", base != 0 and zero > 0,
                f"s_cache was {base:#x}, zero after {zero} frames"))
    return res


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--rom", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--card", default="card-rom")
    args = ap.parse_args(argv)
    args.out.mkdir(parents=True, exist_ok=True)
    img = args.out / "card.img"
    shutil.copyfile(chain.CARD_DIR / f"{args.card}.img", img)
    runner = Runner(args.rom, img)
    chain.run_steps(runner, STEPS, args.out)
    res = check(runner)
    for name, ok, detail in sorted(res):
        print(f"{'PASS' if ok else 'FAIL'} {name}: {detail}")
    return 0 if all(ok for _, ok, _ in res) else 1


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except RunnerError as exc:
        sys.exit(f"swap_probe: {exc}")
