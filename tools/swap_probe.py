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
Two more, because the review's four left two guards unwatched (L8 mutation run):
  A5  a canary poke on the flip frame (odd half still pending): the NEXT frame's pump must not swap
  A6  a box flip taken while s_pose == 1: every cached slot joins the pose at once (put_icon's join)
  A7  the mix picker's pump (box_pick_modal) drains 30/30 on every flip
  A8  B out of the picker with a dirty canary: boxoam_exit must not swap tiles back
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
         "L,w60,L,w60,L,w90")  # pls-509: each box load now also fetches the hovered portrait (~15 frames)
# Plan chain C7d: Menu > Mix > pick the first save > its box picker (box_pick_modal), 30 icons.
MIX_STEPS = "w240,@menu,A,w120,DOWN,A,DOWN,A,START,w120,L,w120"
EXIT_CANARY = 0xDEADBEEF
ICON0_VRAM = 0x06010000 + 512 * 32   # TID_ICON0 (box_oam.c:43) * 32 bytes per tile
VBLANK_MIN = 160
CANARY_OFF = 30 * 512
IDLE_TOTAL = 4800


def drain(runner: Runner, frames: int = 300) -> tuple[int, list[str]]:
    """Steps `frames` frames; at every pose flip checks one frame later that all 30 slots show the pose."""
    flips, bad, prev = 0, [], runner.peek_u8("s_pose")
    for _ in range(frames):
        runner.run(1)
        pose = runner.peek_u8("s_pose")
        if pose != prev:
            flips += 1
            runner.run(1)
            shown = [runner.peek_u8("s_frame_shown", i) for i in range(30)]
            pose = runner.peek_u8("s_pose")
            wrong = [i for i, v in enumerate(shown) if v != pose]
            if wrong:
                bad.append(f"flip {flips}: slots {wrong} != pose {pose}")
        prev = pose
    return flips, bad


def check(runner: Runner) -> list[tuple[str, bool, str]]:
    """Returns [(id, ok, detail)] for A1..A4."""
    res: list[tuple[str, bool, str]] = []
    ok_n = sum(runner.peek_u8("s_cache_ok", i) for i in range(30))
    res.append(("A1 cache_ok==30", ok_n == 30, f"sum={ok_n}"))
    # A3: frame by frame; a flip at frame t must be fully drained at t+1.
    flips, bad = drain(runner)
    ran = 300
    res.append(("A3 pump drains 30/30 one frame after a flip", flips >= 3 and not bad,
                f"flips={flips} {'; '.join(bad[:2])}"))
    # A6: flip boxes (L then R) just after a pose flip to 1; the loaded slots must already show pose 1.
    joined, trials, bad6 = 0, 0, []
    for key in ("L", "R", "L", "R"):
        for _ in range(80):
            prev = runner.peek_u8("s_pose"); runner.run(1)
            if prev == 0 and runner.peek_u8("s_pose") == 1:
                break
        runner.run(1)
        runner.tap(key)
        if runner.peek_u8("s_pose") != 1:
            continue                        # the pose flipped back during the load: no verdict
        runner.run(2)
        trials += 1
        pose = runner.peek_u8("s_pose")
        wrong = [i for i in range(30) if runner.peek_u8("s_cache_ok", i)
                 and runner.peek_u8("s_frame_shown", i) != pose]
        if pose == 1 and wrong:
            bad6.append(f"{key}: slots {wrong} not on pose 1")
        elif pose == 1:
            joined += 1
    res.append(("A6 box flip at pose 1 joins the pose", trials >= 2 and not bad6,
                f"trials={trials} joined={joined} {'; '.join(bad6[:2])}"))
    runner.run(max(0, IDLE_TOTAL - ran))
    n = runner.peek_u32("pls_probe_n")
    vc = [runner.peek_u8("pls_probe_vc", i) for i in range(min(n, 256))]
    low = [v for v in vc if v < VBLANK_MIN]
    res.append(("A2 vblank returns >= 160", len(vc) >= 200 and not low,
                f"n={n} min={min(vc) if vc else None} max={max(vc) if vc else None} under={len(low)}"))
    base = runner.peek_u32("s_cache")
    # A5: poke on the flip frame, then one frame: the pump has odd slots pending and must refuse.
    for _ in range(80):
        prev = runner.peek_u8("s_pose"); runner.run(1)
        if runner.peek_u8("s_pose") != prev:
            break
    runner.core.memory.u32.raw_write(base + CANARY_OFF, 0xDEADBEEF)
    runner.run(1)
    pose = runner.peek_u8("s_pose")
    odd = [i for i in range(1, 30, 2) if runner.peek_u8("s_cache_ok", i)
           and runner.peek_u8("s_frame_shown", i) == pose]
    res.append(("A5 pump refuses on a bad canary", not odd, f"odd slots swapped anyway: {odd}"))
    zero = 0
    for k in range(70):
        if runner.peek_u32("s_cache") == 0:
            zero = k + 1
            break
        runner.run(1)
    res.append(("A4 canary poke zeroes s_cache <= 70 frames", base != 0 and zero > 0,
                f"s_cache was {base:#x}, " + (f"zero after {zero - 1} more frames" if zero else "NOT zeroed in 70 frames")))
    return res


def check_mix(runner: Runner) -> list[tuple[str, bool, str]]:
    """A7: the mix picker's own pump (box_pick_modal) drains 30/30 on every pose flip."""
    ok_n = sum(runner.peek_u8("s_cache_ok", i) for i in range(30))
    flips, bad = drain(runner)
    return [("A7 mix picker pump drains 30/30", ok_n == 30 and flips >= 3 and not bad,
             f"cache_ok={ok_n} flips={flips} {'; '.join(bad[:2])}")]


def check_exit(runner: Runner) -> list[tuple[str, bool, str]]:
    """A8: leaving the picker with a dirty canary must not swap tiles back (boxoam_exit's canary guard)."""
    for _ in range(400):
        if (runner.peek_u8("s_pose") == 1 and runner.peek_u8("s_frame_shown", 0) == 1
                and runner.peek_u8("s_cache_ok", 0)):
            break
        runner.run(1)
    base = runner.peek_u32("s_cache")
    mem = runner.core.memory.u32
    mem.raw_write(base + CANARY_OFF, EXIT_CANARY)
    for k in range(8):
        mem.raw_write(base + 4 * k, EXIT_CANARY)
    runner.tap("B")
    runner.run(10)
    got = mem.raw_read(ICON0_VRAM) & 0xFFFFFFFF
    return [("A8 exit with a dirty canary does not swap", base != 0 and got != EXIT_CANARY,
             f"s_cache={base:#x} icon0 tile word={got:#x}")]


def fresh_session(args: argparse.Namespace, name: str, steps: str) -> Runner:
    """A Runner on a fresh copy of the card image, run through `steps`."""
    img = args.out / f"{name}.img"
    shutil.copyfile(chain.CARD_DIR / f"{args.card}.img", img)
    runner = Runner(args.rom, img)
    chain.run_steps(runner, steps, args.out / name)
    return runner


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
    res += check_mix(fresh_session(args, "mix", MIX_STEPS))
    res += check_exit(fresh_session(args, "exit", STEPS))
    for name, ok, detail in sorted(res):
        print(f"{'PASS' if ok else 'FAIL'} {name}: {detail}")
    return 0 if all(ok for _, ok, _ in res) else 1


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except RunnerError as exc:
        sys.exit(f"swap_probe: {exc}")
