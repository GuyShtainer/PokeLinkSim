#!/usr/bin/env python3
"""Worst-case static stack chain from GCC's -fcallgraph-info=su output.

usage: stack_chain.py BUILD_DIR ROOT [--edge caller=callee]... [--set func=bytes]...

Defaults (override with --set): vsnprintf=1100 siprintf=950 (newlib frames the .ci
files cannot see). Reachable functions with no frame size are printed as ``unsized:``;
a .ci older than its .o is warned about (stale callgraph).

Parses BUILD_DIR/*.ci (VCG ``node:``/``edge:`` records, produced by
``make STACKINFO=1``), merges nodes across translation units (``file:func``
titles resolve by short name), and prints the longest-frame-sum path from ROOT.
Cycles are cut (back edge dropped) and printed. ``--edge`` adds a call the graph
cannot see (indirect call); ``--set`` overrides a frame size (e.g. an external
function or one whose frame is dynamic). Exit 0; prints the total on a line
``TOTAL <n> bytes``.
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

NODE_RE = re.compile(r'^node: \{ title: "([^"]+)" label: "([^"]*)"')
EDGE_RE = re.compile(r'^edge: \{ sourcename: "([^"]+)" targetname: "([^"]+)"')
BYTES_RE = re.compile(r'(\d+) bytes')
DEFAULT_FRAMES = {"vsnprintf": 1100, "siprintf": 950}


def short_name(title: str) -> str:
    """Return the function name of a ``path:func`` or plain ``func`` title."""
    return title.rsplit(":", 1)[-1] if ":" in title else title


def load_graph(build_dir: Path) -> tuple[dict[str, int], dict[str, list[str]]]:
    """Parse every .ci file; return (frame bytes by short name, callees by short name)."""
    frames: dict[str, int] = {}
    callees: dict[str, list[str]] = {}
    files = sorted(build_dir.glob("*.ci"))
    if not files:
        raise SystemExit(f"no .ci files in {build_dir} (build with STACKINFO=1)")
    for path in files:
        obj = path.with_name(path.name.split(".")[0] + ".o")
        if obj.exists() and obj.stat().st_mtime > path.stat().st_mtime + 2.0:
            print(f"warning: {path.name} is older than {obj.name} (stale; rebuild with STACKINFO=1)",
                  file=sys.stderr)
        for line in path.read_text(errors="replace").splitlines():
            node = NODE_RE.match(line)
            if node:
                found = BYTES_RE.search(node.group(2))
                if found:
                    name = short_name(node.group(1))
                    frames[name] = max(frames.get(name, 0), int(found.group(1)))
                continue
            edge = EDGE_RE.match(line)
            if edge:
                src, dst = short_name(edge.group(1)), short_name(edge.group(2))
                if dst not in callees.setdefault(src, []):
                    callees[src].append(dst)
    return frames, callees


def worst_chain(root: str, frames: dict[str, int], callees: dict[str, list[str]],
                cuts: list[str] | None = None) -> tuple[int, list[str]]:
    """Longest path from root by summed frames; back edges are cut and appended to cuts."""
    cuts = [] if cuts is None else cuts
    memo: dict[str, tuple[int, list[str]]] = {}
    on_stack: set[str] = set()

    def visit(name: str) -> tuple[int, list[str]]:
        if name in memo:
            return memo[name]
        on_stack.add(name)
        best: tuple[int, list[str]] = (0, [])
        for callee in callees.get(name, []):
            if callee in on_stack:
                cuts.append(f"{name} -> {callee}")
                continue
            sub = visit(callee)
            if sub[0] > best[0] or (sub[0] == best[0] and not best[1]):
                best = sub
        on_stack.discard(name)
        own = frames.get(name, 0)
        memo[name] = (own + best[0], [f"{name} {own}"] + best[1])
        return memo[name]

    return visit(root)


def reachable(root: str, callees: dict[str, list[str]]) -> set[str]:
    """All function names reachable from root (iterative, cycle-safe)."""
    seen = {root}
    todo = [root]
    while todo:
        for callee in callees.get(todo.pop(), []):
            if callee not in seen:
                seen.add(callee)
                todo.append(callee)
    return seen


def main(argv: list[str]) -> int:
    """CLI entry point."""
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("build_dir", type=Path)
    parser.add_argument("root")
    parser.add_argument("--edge", action="append", default=[], metavar="CALLER=CALLEE")
    parser.add_argument("--set", action="append", default=[], dest="overrides",
                        metavar="FUNC=BYTES")
    args = parser.parse_args(argv)
    frames, callees = load_graph(args.build_dir)
    for spec in args.edge:
        caller, _, callee = spec.partition("=")
        callees.setdefault(caller, []).append(callee)
    for func, size in DEFAULT_FRAMES.items():
        frames.setdefault(func, size)
    for spec in args.overrides:
        func, _, size = spec.partition("=")
        frames[func] = int(size)
    if args.root not in frames:
        raise SystemExit(f"root {args.root!r} has no frame in the graph")
    cuts: list[str] = []
    total, chain = worst_chain(args.root, frames, callees, cuts)
    print("unsized: " + " ".join(sorted(reachable(args.root, callees) - frames.keys())))
    for cut in sorted(set(cuts)):
        print(f"cycle cut: {cut}")
    for entry in chain:
        print(f"  {entry}")
    print(f"TOTAL {total} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
