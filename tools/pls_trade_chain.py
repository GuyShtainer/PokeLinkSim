#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""pls_trade_chain.py -- scripted PokeLinkSim trade chains on the virtual SD (stock build).

    pls_trade_chain.py --rom PokeLinkSim-vsd.gba --img card.img --out DIR \
        --steps "w240,DOWN,A,@menu,..." [--counters] [--elf PATH]
    pls_trade_chain.py --baseline --rom ... --img ... --out DIR --sav-check tools/sav_check

Steps (comma separated):  wN = run N frames (no key) | KEY or KEY+KEY = one tap
(A B SELECT START UP DOWN LEFT RIGHT L R) | @name = save DIR/name.png.
Every step appends a line "idx step frames transactions_delta" to DIR/trace.txt (and
stdout): a caption is a claim about pixels, so look at each PNG, not at this trace alone.
Mode --baseline runs the plan's L1 baseline chain and checks the card with sav_check.
"""
from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from vsd_run import Runner, RunnerError  # noqa: E402

# Trade chain for the two real saves on the card: Menu > Trade > Emerald (1 party mon)
# > FireRed (1 party mon) > confirm > commit. @-names are shots of that state.
BASELINE_STEPS = (
    "w240,@menu,DOWN,A,@save1_list,DOWN,A,@picker1,A,@picker1_added,START,@save2_list,"
    "DOWN,DOWN,DOWN,A,@picker2,A,@picker2_added,START,w260,@confirm,A,w60,@trading,w900,@done"
)


def run_steps(runner: Runner, steps: str, out: Path) -> list[str]:
    """Runs `steps` on `runner`, writing shots under `out`; returns the trace lines."""
    out.mkdir(parents=True, exist_ok=True)
    trace: list[str] = []
    for idx, step in enumerate(s for s in steps.split(",") if s):
        before_f, before_t = runner.frames, runner.counters["transactions"]
        if step.startswith("@"):
            runner.shot(out / f"{step[1:]}.png")
        elif step[0] == "w" and step[1:].isdigit():
            runner.run(int(step[1:]))
        else:
            runner.tap(step)
        trace.append(f"{idx:3d} {step:14s} frames {runner.frames - before_f:5d} "
                     f"tx {runner.counters['transactions'] - before_t:4d}")
    return trace


def sav_check(tool: Path, data: bytes, work: Path) -> tuple[int, str]:
    """Writes `data` to `work` and runs sav_check on it; returns (exit code, stdout)."""
    work.write_bytes(data)
    res = subprocess.run([str(tool), str(work)], capture_output=True, text=True, timeout=30)
    return res.returncode, res.stdout


def mons(report: str) -> list[str]:
    """The party/box mon lines (loc species PID level OT) of a sav_check report."""
    return [ln for ln in report.splitlines() if ln.startswith(("party", "box"))]


def swap_is_exact(rep_pre: dict[str, str], rep_post: dict[str, str]) -> bool:
    """True when each save lost exactly one mon and gained exactly one, with PIDs crossed."""
    def pid(line: str) -> str:
        return line.split()[2]
    names = ("Emerald", "FireRed")
    gone = {n: [x for x in mons(rep_pre[n]) if x not in mons(rep_post[n])] for n in names}
    new = {n: [x for x in mons(rep_post[n]) if x not in mons(rep_pre[n])] for n in names}
    if not all(len(gone[n]) == 1 and len(new[n]) == 1 for n in names):
        return False
    return (pid(gone["Emerald"][0]) == pid(new["FireRed"][0])
            and pid(gone["FireRed"][0]) == pid(new["Emerald"][0]))


def baseline(runner: Runner, out: Path, tool: Path) -> int:
    """The L1 baseline: swap one mon Emerald<->FireRed, prove the card diff and the saves."""
    runner.flush()
    pre = {n: runner.cat(f"/saves/{n}.sav") for n in ("Emerald", "FireRed", "Ruby")}
    trace = run_steps(runner, BASELINE_STEPS, out)
    runner.flush()
    changed = runner.report(
        expect_changed={"/saves/Emerald.sav", "/saves/FireRed.sav", "/saves/Emerald.sav.bak",
                        "/saves/FireRed.sav.bak", "/pokelinksim/log.txt"},
        optional=())
    listing = runner.listing()
    post = {n: runner.cat(f"/saves/{n}.sav") for n in pre}
    lines = trace + [f"card changed paths: {sorted(changed)}", "card listing:", listing]
    rc = 0
    rep_pre: dict[str, str] = {}
    rep_post: dict[str, str] = {}
    for name in ("Emerald", "FireRed"):
        code_a, rep_pre[name] = sav_check(tool, pre[name], out / f"{name}.pre.sav")
        code_b, rep_post[name] = sav_check(tool, post[name], out / f"{name}.post.sav")
        before, after = mons(rep_pre[name]), mons(rep_post[name])
        diff = [f"-{x}" for x in before if x not in after] + [f"+{x}" for x in after if x not in before]
        lines.append(f"{name}: sav_check pre rc={code_a} post rc={code_b}; mon diff: {diff}")
        (out / f"{name}.pre.txt").write_text(rep_pre[name])
        (out / f"{name}.post.txt").write_text(rep_post[name])
        rc |= code_a | code_b
    swap_ok = swap_is_exact(rep_pre, rep_post)
    bak_ok = all(runner.cat(f"/saves/{n}.sav.bak") == pre[n] for n in ("Emerald", "FireRed"))
    lines.append(f"one mon swapped each way (PID match): {swap_ok}; .bak == pre-run save: {bak_ok}")
    rc |= 0 if (swap_ok and bak_ok) else 1
    lines.append(f"Ruby byte-identical: {pre['Ruby'] == post['Ruby']}")
    rc |= 0 if pre["Ruby"] == post["Ruby"] else 1
    (out / "trace.txt").write_text("\n".join(lines) + "\n")
    print("\n".join(lines))
    return rc


def main(argv: list[str]) -> int:
    """CLI entry point."""
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("--rom", type=Path, required=True)
    ap.add_argument("--img", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--steps", default="")
    ap.add_argument("--counters", action="store_true", help="print the final counters")
    ap.add_argument("--elf", type=Path)
    ap.add_argument("--baseline", action="store_true")
    ap.add_argument("--sav-check", type=Path, default=HERE / "sav_check")
    args = ap.parse_args(argv)
    runner = Runner(args.rom, args.img, elf=args.elf)
    if args.baseline:
        return baseline(runner, args.out, args.sav_check)
    trace = run_steps(runner, args.steps, args.out)
    (args.out / "trace.txt").write_text("\n".join(trace) + "\n")
    print("\n".join(trace))
    if args.counters:
        print(f"counters: {runner.counters}")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except RunnerError as exc:
        sys.exit(f"pls_trade_chain: {exc}")
