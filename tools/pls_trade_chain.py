#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""pls_trade_chain.py -- scripted PokeLinkSim trade chains on the virtual SD (stock build).

    pls_trade_chain.py --rom PokeLinkSim-vsd.gba --card card --out DIR --steps "w240,@menu,..."
        [--counters] [--check-saves] [--expect-swaps N --locs "A1,A2/B1,B2" | --expect-unchanged]
    pls_trade_chain.py --baseline --rom PokeLinkSim-vsd.gba --out DIR

Steps (comma separated):
  wN          run N frames
  KEY         one tap; KEY+KEY one chord (A B L R UP DOWN LEFT RIGHT START SELECT)
  hN:KEY      hold KEY for N frames, then release
  @name       save DIR/name.png
  !readfail   from now on every SD read fails        !readok  reads work again
  %name       dump VRAM (96 KiB), OAM (1 KiB), palette (1 KiB) to DIR/name.{vram,oam,pal}
  n:KEY       a bare tap: key down for the hold frames, up, NO settle and NO quiesce (so `until:` still sees
              the first frame of what the key started)
  !knob:NAME=VAL  set a VsdImage fault field from now on (protect, fail_all_writes, fail_write_in, fail_at,
                  lie_after, lie_writes, fail_reads_after, fail_read_at; anything else is a RunnerError)
  flip32:OFF      invert the u32 at cartridge offset OFF (0x08000000+OFF): the "patched running image" case
  peek32:SYM+OFF:NAME  write the u32 at SYM+OFF as 8 hex digits to DIR/NAME.txt
  until:SYM>=VAL:MAXF   run one frame at a time until the u16 at symbol SYM is >= VAL (RunnerError after MAXF frames)
Every step appends a line "idx step frames tx" to DIR/trace.txt (and stdout): a caption is a
claim about pixels, so look at each PNG, not at this trace alone.

--card {card,card-evo,card-rom} copies $HOME/.cache/pokelinksim-vsd/<card>.img to
DIR/card.img and runs on the copy (tools/mk_card.sh builds the templates); --img runs on
the given image in place. Exactly one of the two is required.
"""
from __future__ import annotations

import argparse
import re
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from vsd_run import HOLD, KEY, Runner, RunnerError  # noqa: E402

CARD_DIR = Path.home() / ".cache" / "pokelinksim-vsd"
GAMES = ("Emerald", "Ruby", "Sapphire", "FireRed", "LeafGreen")
CARDS = (("card", "card-evo", "card-rom", "card-noanim")
         + tuple(f"card-rom-{g}{sfx}" for g in GAMES for sfx in ("", "-noanim")))
KNOB_RE = re.compile(r"^!knob:([a-z_]+)=(-?\d+|true|false)$")
KNOBS = ("protect", "fail_all_writes", "fail_write_in", "fail_at", "lie_after", "lie_writes",
         "fail_reads_after", "fail_read_at")
PEEK_RE = re.compile(r"^peek32:([A-Za-z_]\w*)\+(\d+):(\w+)$")
UNTILZ_RE = re.compile(r"^untilz:([A-Za-z_]\w*):(\d+)$")   # run until the u8 at SYM is 0 (pls-509: pose-phase align)
UNTIL_RE = re.compile(r"^until:([A-Za-z_]\w*)>=(\w+):(\d+)$")
DUMP_REGIONS = (("vram", 0x06000000, 0x18000), ("oam", 0x07000000, 0x400), ("pal", 0x05000000, 0x400))
# Files the app may rewrite in any run (folder changes persist last_dir).
APP_FILES = ("/pokelinksim/log.txt", "/pokelinksim/settings.ini")
HOLD_RE = re.compile(r"^h(\d+):(\S+)$")

# Menu > Trade > Emerald (save 1, row 1) > FireRed (save 2, row 2) > S2 > S5 confirm > APPROVE > S6 crossing > S8, one
# pair each (Emerald box1.0 <-> FireRed box1.1). Every flow-changing lane rewrites this.
BASELINE_STEPS = (
    "w240,@menu,DOWN,A,w120,@s1_list,DOWN,A,w30,DOWN,A,w30,START,w30,@s2_empty,A,w120,"
    "L,L,L,L,L,L,L,w30,A,A,w120,L,L,w30,RIGHT,A,A,w60,@s2_1,START,w260,@s5,A,w40,@s6,"
    "w1000,@done"
)

KEYS_RE = re.compile(r"^(?:h\d+:)?(?:A|B|L|R|UP|DOWN|LEFT|RIGHT|START|SELECT)(?:\+\w+)*$")


def spaced(steps: str, gap: int = 20, wscale: int = 1) -> str:
    """`steps` with `w<gap>` between every two adjacent key steps and every wait multiplied by `wscale`:
    card-rom chains lose taps while an icon load is in flight (L8 lesson), so taps need a gap and
    the waits need room."""
    out: list[str] = []
    for tok in (t for t in steps.split(",") if t):
        if out and KEYS_RE.match(tok) and KEYS_RE.match(out[-1]):
            out.append(f"w{gap}")
        if tok[0] == "w" and tok[1:].isdigit():
            tok = f"w{int(tok[1:]) * wscale}"
        out.append(tok)
    return ",".join(out)


# E1 (fuse F2): Menu > Trade > Emerald/FireRed picker, box 5 (the post-L8 C7 prefix: START,w30,A opens the box
# grid, L,w20,L,w20,L,w30 lands on box 5), the box view dump, SELECT opens the summary, its dump. Run with
# anim=0 cards (the pose beat and portrait are frame-driven). `%box` / `%sum` are the dumps compared.
E1_STEPS = ("w240,DOWN,A,w120,DOWN,A,w30,DOWN,A,w30,START,w30,A,w120,L,w60,L,w60,L,w90,w60,untilz:s_pose:200,until:s_pose>=1:200,w4,@box,%box,"
            "SELECT,w120,w60,@sum,%sum")
# Settings, Art ROM row (UP,UP,UP from Style wraps About, Fuse, Art ROM: 12 rows since F3b), then A for the info box.
SETTINGS_STEPS = "w240,DOWN,DOWN,A,w60,UP,w20,UP,w20,UP,w60,@settings,A,w60,@settings_info"
# The crossing (anim on): the BASELINE_STEPS prefix to APPROVE, spaced, then wait for t >= 128 and dump it.
# pls-509: each hover now fetches a portrait (SD ~15 frames, fused fewer), so the pose-beat phase at a pick differs
# between SD and fused; align both runs on a fresh pose flip before each pick.
ALIGN = "untilz:s_pose:200,until:s_pose>=1:200,w4"
CROSS_PREFIX = (BASELINE_STEPS.rsplit(",A,w40,@s6,w1000,@done", 1)[0]
                .replace("w30,A,A,w120", f"w30,{ALIGN},A,A,w120").replace("RIGHT,A,A,w60", f"RIGHT,{ALIGN},A,A,w60"))
CROSS_STEPS = (spaced(CROSS_PREFIX, gap=100, wscale=2)
               + ",n:A,until:g_tanim_t>=128:4000,%cross,@cross")


def dump_screen(runner: Runner, out: Path, name: str) -> None:
    """Writes the raw VRAM / OAM / palette of the current frame to out/name.{vram,oam,pal}."""
    raw = runner.core.memory.u16.raw_read
    for ext, base, size in DUMP_REGIONS:
        data = bytearray()
        for a in range(base, base + size, 2):
            data += (raw(a) & 0xFFFF).to_bytes(2, "little")
        (out / f"{name}.{ext}").write_bytes(bytes(data))


def run_until(runner: Runner, sym: str, val: int, maxf: int) -> None:
    """Runs one frame at a time until the u16 at `sym` is >= val; RunnerError after maxf frames."""
    addr = runner.symbol(sym)
    for _ in range(maxf):
        if (runner.core.memory.u16.raw_read(addr) & 0xFFFF) >= val:
            return
        runner.run(1)
    if (runner.core.memory.u16.raw_read(addr) & 0xFFFF) < val:
        raise RunnerError(f"until: {sym} never reached {val} in {maxf} frames")


def run_until0(runner: Runner, sym: str, maxf: int) -> None:
    """Runs one frame at a time until the byte at `sym` is 0; RunnerError after maxf frames."""
    for _ in range(maxf):
        if runner.peek_u8(sym) == 0:
            return
        runner.run(1)
    if runner.peek_u8(sym) != 0:
        raise RunnerError(f"untilz: {sym} never reached 0 in {maxf} frames")


def set_knob(runner: Runner, step: str) -> None:
    """`!knob:NAME=VAL`: sets one fault field of the virtual card from this step on (RunnerError on a typo)."""
    m = KNOB_RE.match(step)
    if not m or m.group(1) not in KNOBS:
        raise RunnerError(f"unknown knob step {step!r} (known: {', '.join(KNOBS)})")
    val = m.group(2)
    cur = getattr(runner.server.image, m.group(1))
    setattr(runner.server.image, m.group(1),
            (val == "true") if isinstance(cur, bool) else int(val))


def run_steps(runner: Runner, steps: str, out: Path) -> list[str]:
    """Runs `steps` on `runner`, writing shots under `out`; returns the trace lines."""
    out.mkdir(parents=True, exist_ok=True)
    trace: list[str] = []
    for idx, step in enumerate(s for s in steps.split(",") if s):
        before_f, before_t = runner.frames, runner.counters["transactions"]
        hold = HOLD_RE.match(step)
        until = UNTIL_RE.match(step)
        untilz = UNTILZ_RE.match(step)
        if step.startswith("@"):
            runner.shot(out / f"{step[1:]}.png")
        elif step.startswith("%"):
            dump_screen(runner, out, step[1:])
        elif step.startswith("n:") and step[2:] in KEY:
            runner.core.set_keys(raw=KEY[step[2:]])
            runner.run(HOLD)
            runner.core.set_keys(raw=0)
        elif untilz:
            run_until0(runner, untilz.group(1), int(untilz.group(2)))
        elif until:
            run_until(runner, until.group(1), int(until.group(2), 0), int(until.group(3)))
        elif step.startswith("flip32:"):
            addr = 0x08000000 + int(step[7:], 0)
            runner.core.memory.u32.raw_write(addr, runner.core.memory.u32.raw_read(addr) ^ 0xFFFFFFFF)
        elif step.startswith("peek32:"):
            pk = PEEK_RE.match(step)
            if not pk:
                raise RunnerError(f"bad peek32 step {step!r}")
            (out / f"{pk.group(3)}.txt").write_text(f"{runner.peek_u32(pk.group(1), int(pk.group(2))):08x}\n")
        elif step.startswith("!knob:"):
            set_knob(runner, step)
        elif step == "!readfail":
            runner.server.image.fail_reads_after = 0
        elif step == "!readok":
            runner.server.image.fail_reads_after = -1
        elif step[0] == "w" and step[1:].isdigit():
            runner.run(int(step[1:]))
        elif hold:
            runner.tap(hold.group(2), hold=int(hold.group(1)))
        elif step.startswith("!"):
            raise RunnerError(f"unknown ! token {step!r}")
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


def mons(report: str) -> dict[str, str]:
    """{loc: PID} for the party/box mon lines of a sav_check report ("empty" if no PID)."""
    found: dict[str, str] = {}
    for ln in report.splitlines():
        if ln.startswith(("party", "box")):
            parts = ln.split()
            found[parts[0]] = parts[2] if len(parts) > 2 else "empty"
    return found


def card_paths(listing: str) -> set[str]:
    """The file paths of a `vsd_img list` text (each line is "path size crc")."""
    return {ln.rsplit(" ", 2)[0] for ln in listing.splitlines() if ln.strip()}


def swaps_problems(pre_a: dict[str, str], pre_b: dict[str, str], post_a: dict[str, str],
                   post_b: dict[str, str], locs_a: list[str], locs_b: list[str]) -> list[str]:
    """Problems with an N-pair swap: crossed PIDs at the locs, every other mon unchanged."""
    bad: list[str] = []
    for i, (la, lb) in enumerate(zip(locs_a, locs_b)):
        if post_a.get(la) != pre_b.get(lb) or pre_b.get(lb) is None:
            bad.append(f"pair {i}: A {la} holds {post_a.get(la)}, expected B's {lb} {pre_b.get(lb)}")
        if post_b.get(lb) != pre_a.get(la) or pre_a.get(la) is None:
            bad.append(f"pair {i}: B {lb} holds {post_b.get(lb)}, expected A's {la} {pre_a.get(la)}")
    for name, pre, post, locs in (("A", pre_a, post_a, locs_a), ("B", pre_b, post_b, locs_b)):
        for loc in (set(pre) | set(post)) - set(locs):
            if pre.get(loc) != post.get(loc):
                bad.append(f"{name} {loc} changed outside the pairs: {pre.get(loc)} -> {post.get(loc)}")
    return bad


def parse_locs(text: str, expect_n: int) -> tuple[list[str], list[str]]:
    """Splits "A1,A2/B1,B2" into the two loc lists; each must hold at least `expect_n`."""
    left, sep, right = text.partition("/")
    locs_a = [x for x in left.split(",") if x]
    locs_b = [x for x in right.split(",") if x]
    if not sep or len(locs_a) < expect_n or len(locs_b) < expect_n:
        raise RunnerError(f"--locs {text!r} needs 'A,..../B,...' with at least {expect_n} each")
    return locs_a[:expect_n], locs_b[:expect_n]


class Verifier:
    """The pre-run snapshot of the card plus the post-run checks of one chain run."""

    def __init__(self, runner: Runner, args: argparse.Namespace, out: Path) -> None:
        self.runner, self.args, self.out = runner, args, out
        runner.flush()
        self.pre_paths = card_paths(runner.listing())
        self.pre = {p: runner.cat(p) for p in sorted(self.pre_paths) if p.endswith(".sav")}
        self.lines: list[str] = []
        self.rc = 0

    def _sav_reports(self, tag: str, data: dict[str, bytes]) -> dict[str, str]:
        reports: dict[str, str] = {}
        for path in (self.args.save_a, self.args.save_b):
            name = path.strip("/").replace("/", "_")
            code, rep = sav_check(self.args.sav_check, data[path], self.out / f"{name}.{tag}.sav")
            (self.out / f"{name}.{tag}.txt").write_text(rep)
            self.lines.append(f"{path}: sav_check {tag} rc={code}")
            self.rc |= code
            reports[path] = rep
        return reports

    def _fail(self, msg: str) -> None:
        self.lines.append(f"FAIL: {msg}")
        self.rc |= 1

    def run_checks(self) -> int:
        """Runs every requested post-run check; returns 0 only if all passed."""
        args = self.args
        self.runner.flush()
        post_paths = card_paths(self.runner.listing())
        post = {p: self.runner.cat(p) for p in sorted(self.pre)}
        baks_pre = {p for p in self.pre_paths if p.endswith(".bak")}
        baks_post = {p for p in post_paths if p.endswith(".bak")}
        if args.check_saves:
            pre_rep = self._sav_reports("pre", self.pre)
            post_rep = self._sav_reports("post", post)
        if args.expect_unchanged:
            self._check_unchanged(post, post_paths, baks_pre, baks_post)
        if args.expect_swaps:
            if not args.check_saves:
                self._fail("--expect-swaps needs --check-saves")
            else:
                self._check_swaps(pre_rep, post_rep, post, post_paths, baks_post)
        return self.rc

    def _check_unchanged(self, post: dict[str, bytes], post_paths: set[str],
                         baks_pre: set[str], baks_post: set[str]) -> None:
        try:
            self.runner.report(expect_changed=(), optional=APP_FILES)
        except RunnerError as exc:
            self._fail(str(exc))
        changed = [p for p in self.pre if post.get(p) != self.pre[p]]
        tmp = sorted(p for p in post_paths if p.endswith(".tmp"))
        self.lines.append(f"unchanged: saves changed={changed} new .bak={sorted(baks_post - baks_pre)} .tmp={tmp}")
        if changed or baks_post != baks_pre or tmp:
            self._fail("a save changed, or a .bak/.tmp appeared")

    def _check_swaps(self, pre_rep: dict[str, str], post_rep: dict[str, str],
                     post: dict[str, bytes], post_paths: set[str], baks_post: set[str]) -> None:
        a, b, args = self.args.save_a, self.args.save_b, self.args
        locs_a, locs_b = parse_locs(args.locs or "", args.expect_swaps)
        bad = swaps_problems(mons(pre_rep[a]), mons(pre_rep[b]), mons(post_rep[a]),
                             mons(post_rep[b]), locs_a, locs_b)
        want_baks = {a + ".bak", b + ".bak"}
        try:
            self.runner.report(expect_changed={a, b} | want_baks, optional=APP_FILES)
        except RunnerError as exc:
            self._fail(str(exc))
        if baks_post != want_baks:
            bad.append(f".bak set {sorted(baks_post)} != {sorted(want_baks)}")
        for path in (a, b):
            if path + ".bak" in post_paths and self.runner.cat(path + ".bak") != self.pre[path]:
                bad.append(f"{path}.bak differs from the pre-run save")
        others = [p for p in self.pre if p not in (a, b) and post[p] != self.pre[p]]
        if others:
            bad.append(f"other saves changed: {others}")
        self.lines.append(f"swaps: {args.expect_swaps} pair(s) {locs_a} <-> {locs_b}; problems={bad}")
        if bad:
            self._fail("swap check")


def make_parser() -> argparse.ArgumentParser:
    """The CLI definition."""
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("--rom", type=Path, required=True)
    ap.add_argument("--img", type=Path, help="run on this image in place (override of --card)")
    ap.add_argument("--card", choices=CARDS, help="run on a copy of the named card template")
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--steps", default="")
    ap.add_argument("--counters", action="store_true", help="print the final counters")
    ap.add_argument("--elf", type=Path)
    ap.add_argument("--baseline", action="store_true")
    ap.add_argument("--smoke", action="store_true", help="self-test of the %%dump and until: tokens (CASE lines)")
    ap.add_argument("--sav-check", type=Path, default=HERE / "sav_check")
    ap.add_argument("--save-a", default="/saves/Emerald.sav")
    ap.add_argument("--save-b", default="/saves/FireRed.sav")
    ap.add_argument("--check-saves", action="store_true")
    ap.add_argument("--expect-swaps", type=int, default=0)
    ap.add_argument("--locs", default="", help='sav_check locs "A1,A2/B1,B2"')
    ap.add_argument("--expect-unchanged", action="store_true")
    return ap


def resolve_image(args: argparse.Namespace) -> Path:
    """Returns the image to run on (copying a --card template into --out)."""
    if args.img:
        return args.img
    if not args.card:
        raise RunnerError("one of --card or --img is required")
    src = CARD_DIR / f"{args.card}.img"
    if not src.is_file():
        raise RunnerError(f"{src} missing: run tools/mk_card.sh")
    args.out.mkdir(parents=True, exist_ok=True)
    dst = args.out / "card.img"
    shutil.copyfile(src, dst)
    return dst


def smoke(args: argparse.Namespace) -> int:
    """CASE lines for the %dump and until: tokens, on the title/menu screen; returns 0 if all pass."""
    runner = Runner(args.rom, resolve_image(args), elf=args.elf)
    run_steps(runner, "w240", args.out)
    results: list[bool] = []
    run_steps(runner, "%smoke_a,w30,%smoke_b", args.out)
    same = all((args.out / f"smoke_a.{e}").read_bytes() == (args.out / f"smoke_b.{e}").read_bytes()
               for e, _, _ in DUMP_REGIONS)
    sizes = all((args.out / f"smoke_a.{e}").stat().st_size == n for e, _, n in DUMP_REGIONS)
    print(f"CASE static dumps 30 frames apart byte-equal: {'ok' if same and sizes else 'FAIL'}")
    results.append(same and sizes)
    try:
        run_steps(runner, "until:g_pls_stamp_salt>=1:20", args.out)
        raised = False
    except RunnerError:
        raised = True
    print(f"CASE until: on a symbol that never moves raises: {'ok' if raised else 'FAIL'}")
    results.append(raised)
    pose_addr = runner.symbol("s_pose")
    runner.core.memory.u8.raw_write(pose_addr, 0)
    run_steps(runner, "untilz:s_pose:5", args.out)             # control: already 0 returns at once
    runner.core.memory.u8.raw_write(pose_addr, 1)
    try:
        run_steps(runner, "untilz:s_pose:5", args.out)
        raised_z = False
    except RunnerError:
        raised_z = True
    runner.core.memory.u8.raw_write(pose_addr, 0)
    print(f"CASE untilz: on a symbol that never reaches 0 raises: {'ok' if raised_z else 'FAIL'}")
    results.append(raised_z)
    ok = sum(results)
    print(f"CASES {ok}/{len(results)}")
    return 0 if ok == len(results) else 1


def main(argv: list[str]) -> int:
    """CLI entry point."""
    args = make_parser().parse_args(argv)
    if args.smoke:
        return smoke(args)
    if args.baseline:
        args.steps = BASELINE_STEPS
        args.card = args.card or (None if args.img else "card")
        args.check_saves, args.expect_swaps, args.locs = True, 1, "box1.0/box1.1"
    runner = Runner(args.rom, resolve_image(args), elf=args.elf)
    verifier = Verifier(runner, args, args.out)
    trace = run_steps(runner, args.steps, args.out)
    rc = verifier.run_checks()
    lines = trace + verifier.lines
    (args.out / "trace.txt").write_text("\n".join(lines) + "\n")
    print("\n".join(lines))
    if args.counters:
        print(f"counters: {runner.counters}")
    return rc


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except RunnerError as exc:
        sys.exit(f"pls_trade_chain: {exc}")
