#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""fuse_e2.py -- the on-cart fuse proofs E2, E2b, E3, E4 of the fuse plan (section 7) in mGBA.

    fuse_e2.py --out DIR [--shots DIR]     (env: PLS_ROM_DIR, VSD_MGBA_VENDOR; needs PokeLinkSim-vsd.{gba,elf}
                                            and the vsd_img tool built by tools/build_vsd_host.sh)

Every run is PokeLinkSim-vsd.gba on a card from tools/mk_fuse_card.sh, driven by tools/pls_trade_chain.py.
Cards (64 MB) and fused images live under --out and are deleted as each scenario ends; nothing ROM-derived
(hash, size) is printed. Counted lines: "E2 GAMES n/2", "E2b CASES n/2", "E3 CASES n/N", "E4 CASES n/N", "E5 CASES n/2"; two
planted-reds ("PLANTED-RED E2", "PLANTED-RED E3"); E5 planted-red = FUSE_E2_STEM=<mutant build> --only e5. Exit 0 only if everything passed.
With --shots the named screens (@name) are also copied to the shots dir with each chain's trace.
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
STEM = os.environ.get("FUSE_E2_STEM", "PokeLinkSim-vsd")      # the planted-red run uses the mutant build
VSD_GBA, VSD_ELF = ROOT / f"{STEM}.gba", ROOT / f"{STEM}.elf"
os.environ["APP_GBA"] = str(VSD_GBA)                          # mk_fuse_card.sh: the card carries the same stamped file
VI = Path(os.environ.get("VSD_IMG_BIN", "/tmp/vsd_img"))
ROM_DIR = Path(os.environ.get("PLS_ROM_DIR", "/Users/guyshtainer/VSCodeProjects/gba-toolkit/roms"))
FU = {"OK": 0, "CANCELLED": 1, "NO_SPACE": 2, "FRAGMENTED": 3, "IO": 4, "VERIFY": 5, "UNVERIFIED": 6}
RES_ST, RES_CRC = 0, 12          # FuseResult: st is one byte (short enums), crc32 at offset 12 on the ARM ABI
NAV = "w240,DOWN,DOWN,A,w60,UP,w20,UP,w60"          # main menu > Settings > the Fuse row (UP = About, UP = Fuse)
EXW = 6000    # frames: the F3c whole-file check (16 MiB read + CRC32, ~4,700 frames emulated) runs before Confirm
RUN = NAV + f",A,w{EXW}"                             # ... A: locate, the exact check, then Screen 1
DONE = "until:s_fuse_done>=2:60000,w30"
PEEK = "peek32:s_fuse_res+0:st,peek32:s_fuse_res+12:crc"

W: Path
SHOTS: "Path | None" = None
FAILS: list[str] = []


def sh(*cmd, **kw) -> subprocess.CompletedProcess:
    return subprocess.run([str(c) for c in cmd], capture_output=True, text=True, **kw)


def card(name: str, game: str, *opts: str, mb: int = 64) -> Path:
    img = W / f"{name}.img"
    res = sh("sh", HERE / "mk_fuse_card.sh", img, game, mb, *opts)
    if res.returncode:
        raise SystemExit(f"mk_fuse_card failed: {res.stderr[-300:]}")
    return img


def chain(img: Path, steps: str, tag: str, *extra: str, rom: "Path | None" = None, unchanged: bool = False):
    """One chain run on `img` in place. Returns (rc, out dir). Shots are copied under --shots by tag."""
    out = W / f"run-{tag}"
    shutil.rmtree(out, ignore_errors=True)
    cmd = [sys.executable, HERE / "pls_trade_chain.py", "--rom", rom or VSD_GBA, "--elf", VSD_ELF, "--img", img,
           "--out", out, "--steps", steps, *extra]
    if unchanged:
        cmd.append("--expect-unchanged")
    res = sh(*cmd)
    if res.returncode:
        print(f"  chain {tag} rc={res.returncode}: {res.stdout[-300:]}{res.stderr[-300:]}")
    if SHOTS:
        SHOTS.mkdir(parents=True, exist_ok=True)
        for png in out.glob("*.png"):
            shutil.copyfile(png, SHOTS / png.name)
        tr = out / "trace.txt"
        if tr.exists():
            shutil.copyfile(tr, SHOTS / f"trace-{tag}.txt")
    return res.returncode, out


def peek(out: Path, name: str) -> int:
    return int((out / f"{name}.txt").read_text().strip(), 16)


def cat(img: Path, path: str) -> bytes:
    res = subprocess.run([str(VI), "cat", str(img), path], capture_output=True)
    return res.stdout if res.returncode == 0 else b""


def ls(img: Path, d: str) -> list[str]:
    res = sh(VI, "ls", img, d)
    return res.stdout.split() if res.returncode == 0 else []


def script_fuse(game: str) -> Path:
    out = W / f"script-{game}.gba"
    if not out.exists():
        res = sh(sys.executable, "-I", HERE / "fuse_rom.py", VSD_GBA, ROM_DIR / f"{game}.gba", "-o", out)
        if res.returncode:
            raise SystemExit(f"fuse_rom.py {game}: {res.stdout[-200:]}{res.stderr[-200:]}")
    return out


def check(name: str, ok: bool, detail: str = "") -> bool:
    print(f"  {'ok  ' if ok else 'FAIL'} {name}{(': ' + detail) if detail else ''}")
    if not ok:
        FAILS.append(name)
    return ok


def drop(*imgs: Path) -> None:
    for i in imgs:
        i.unlink(missing_ok=True)
        i.with_name(i.name + ".pre").unlink(missing_ok=True)


# ---------------------------------------------------------------- E2
def e2() -> int:
    print("== E2 byte identity (Emerald, then FireRed over it)")
    good = 0
    emerald_out = W / "emerald-cart.gba"
    img = card("e2a", "Emerald", "--pat")
    rc, out = chain(img, RUN + ",@fuse_confirm,A,w300,@fuse_progress," + DONE + ",@fuse_ok," + PEEK, "e2-emerald")
    got = cat(img, "/gba/PokeLinkSim.gba")
    emerald_out.write_bytes(got)
    want = script_fuse("Emerald").read_bytes()
    ok = (rc == 0 and got == want
          and peek(out, "crc") == zlib.crc32(want) and (peek(out, "st") & 0xFF) == FU["OK"]
          and "PokeLinkSim.pat" not in ls(img, "/PATCH") and "PokeLinkSim-artless.pat" in ls(img, "/PATCH")
          and "fuse.tmp" not in ls(img, "/pokelinksim"))
    good += check("Emerald: cmp == script, screen CRC32 == script's, .pat cleared, -artless.pat kept, no fuse.tmp", ok)
    drop(img)
    img = card("e2b", "FireRed", "--pat", "--old", str(emerald_out))
    rc, out = chain(img, RUN + ",@fuse_confirm_replace,A,w300," + DONE + ",@fuse_ok_replace," + PEEK, "e2-firered")
    got2 = cat(img, "/gba/PokeLinkSim.gba")
    want2 = script_fuse("FireRed").read_bytes()
    ok = (rc == 0 and got2 == want2 and peek(out, "crc") == zlib.crc32(want2)
          and "fuse.tmp" not in ls(img, "/pokelinksim"))
    good += check("FireRed over the old Emerald output: cmp == script, no fuse.tmp", ok)
    drop(img)
    red = emerald_out.read_bytes() != script_fuse("FireRed").read_bytes()
    print(f"PLANTED-RED E2: cart Emerald output vs script FireRed output differ: {'ok' if red else 'EQUAL (vacuous)'}")
    if not red:
        FAILS.append("planted-red E2")
    emerald_out.unlink(missing_ok=True)
    print(f"E2 GAMES {good}/2")
    return good


# ---------------------------------------------------------------- E2b
PICK = ",A,w100,B,w60"          # the info box A, the picker (starts in /pokelinksim), B up to the root


def e2b() -> int:
    print("== E2b locate")
    good = 0
    img = card("e2b1", "Emerald", "--no-recent", "--app", "/pokelinksim/PokeLinkSim-artless.gba")
    steps = (NAV + ",A,w200,@fuse_pick_app,A,w100,@fuse_pick_gba,DOWN,A,w" + str(EXW) + ",@fuse_confirm_picked,A,w60,"
             + DONE + ",@fuse_ok_picked," + PEEK)
    rc, out = chain(img, steps, "e2b-nohint")
    good += check("no hint: box, picker in /pokelinksim, pick the started file -> Confirm -> fused next to it",
                  rc == 0 and (peek(out, "st") & 0xFF) == FU["OK"]
                  and cat(img, "/pokelinksim/PokeLinkSim.gba") == script_fuse("Emerald").read_bytes())
    drop(img)
    img = card("e2b2", "Emerald", "--recent", "/roms/Emerald.gba")
    steps = (NAV + ",A,w200,@fuse_pick_app_hint" + PICK + ",@fuse_pick_root,DOWN,DOWN,DOWN,A,w60,DOWN,A,w100,@fuse_not_app,A,w60,@fuse_not_app_back")
    rc, out = chain(img, steps, "e2b-badhint", unchanged=True)
    good += check("hint = the ROM: same box; picking the ROM -> Not this app's file (card diff = log only)", rc == 0)
    drop(img)
    print(f"E2b CASES {good}/2")
    return good


# ---------------------------------------------------------------- E3
def e3() -> tuple[int, int]:
    print("== E3 faults")
    good, total = 0, 0

    def case(name: str, ok: bool, detail: str = "") -> None:
        nonlocal good, total
        total += 1
        good += check(name, ok, detail)

    img = card("e3a", "Emerald", "--pat")
    rc, out = chain(img, RUN + ",!knob:fail_at=12000,A,w200," + DONE + ",@fuse_write_failed," + PEEK, "e3-failat", unchanged=True)
    case("fail_at mid-file -> write failed, card diff = log only, .pat still listed",
         rc == 0 and (peek(out, "st") & 0xFF) == FU["IO"] and "PokeLinkSim.pat" in ls(img, "/PATCH")
         and "fuse.tmp" not in ls(img, "/pokelinksim"), f"st={peek(out, 'st') & 0xFF}")
    drop(img)
    img = card("e3b", "Emerald", "--pat")
    rc, out = chain(img, RUN + ",A,w200," + DONE + ",@fuse_ok_noknob," + PEEK, "e3-noknob")
    ok = rc == 0 and (peek(out, "st") & 0xFF) == FU["OK"]
    print(f"PLANTED-RED E3: the same chain with the knob unset reaches @fuse_ok: {'ok' if ok else 'FAIL'}")
    if not ok:
        FAILS.append("planted-red E3")
    drop(img)
    img = card("e3c", "Emerald", "--pat")
    chain(img, RUN + ",A,w400", "e3-killed")                        # the chain ends mid-write
    left = "fuse.tmp" in ls(img, "/pokelinksim")
    rc, out = chain(img, RUN + ",A,w200," + DONE + ",@fuse_ok_after_kill," + PEEK, "e3-rerun")
    case("run cut mid-write leaves fuse.tmp; the next run frees it and succeeds, byte-equal to the script",
         left and rc == 0 and (peek(out, "st") & 0xFF) == FU["OK"] and cat(img, "/gba/PokeLinkSim.gba") == script_fuse("Emerald").read_bytes()
         and "fuse.tmp" not in ls(img, "/pokelinksim"), f"tmp_left_after_cut={left}")
    drop(img)
    img = card("e3d", "Emerald", "--pat")
    rc, out = chain(img, RUN + ",A,w300,h150:B,w10,@fuse_stop_box,A,w200,@fuse_cancelled,peek32:s_fuse_res+0:st", "e3-cancel", unchanged=True)
    case("B then A (stop) -> Stopped, card diff = log only, .pat still listed",
         rc == 0 and (peek(out, "st") & 0xFF) == FU["CANCELLED"] and "PokeLinkSim.pat" in ls(img, "/PATCH"))
    drop(img)
    emerald = W / "old-emerald.gba"
    emerald.write_bytes(script_fuse("Emerald").read_bytes())
    img = card("e3e", "FireRed", "--pat", "--old", str(emerald))
    rc, out = chain(img, RUN + f",!knob:lie_after={LIE_AFTER},A,w200," + DONE + ",@fuse_unverified," + PEEK + ",peek32:s_fuse_uvold+0:uvo", "e3-lie")
    old_kept = cat(img, "/gba/PokeLinkSim.gba") == emerald.read_bytes()
    why = (peek(out, "st") >> 8) & 0xFF
    case("lie_after on the swap -> Unverified (why = fuse.tmp still there), fuse.tmp kept, .pat still listed",
         rc == 0 and (peek(out, "st") & 0xFF) == FU["UNVERIFIED"] and why == 2
         and "fuse.tmp" in ls(img, "/pokelinksim") and "PokeLinkSim.pat" in ls(img, "/PATCH")
         and old_kept is False and (peek(out, "uvo") & 0xFF) == 1,
         f"why={why} old_output_kept={old_kept} (the unlink landed, the rename lied: screen line 2 says 'Old file may be gone.')")
    drop(img)
    emerald.unlink(missing_ok=True)
    img = card("e3f", "Emerald", "--pat")
    rc, out = chain(img, "flip32:0xB8," + NAV + ",@fuse_cleanboot,A,w60,@fuse_cleanboot_info,B,w30,@fuse_cleanboot_back", "e3-patched", unchanged=True)
    case("patched running image -> Clean boot needed (row, hint), then A -> the info box", rc == 0)
    drop(img)
    return good, total


LIE_AFTER = 33365      # sectors that land before the swap's directory writes lie (tuned by hand, see e3 lie case)


# ---------------------------------------------------------------- E4
# ---------------------------------------------------------------- E5 (F3c exact dump)
def e5() -> tuple[int, int]:
    print("== E5 exact dump (one byte flipped, outside the header)")
    good, total = 0, 0

    def case(name: str, ok: bool, detail: str = "") -> None:
        nonlocal good, total
        total += 1
        good += check(name, ok, detail)

    img = card("e5a", "Emerald", "--pat", "--flip")
    steps = (NAV + f",A,w1500,@fuse_checking,w{EXW},@fuse_not_exact,peek32:s_exact_res+0:ex,A,w120,peek32:s_fuse_done+0:done,B,w60,@fuse_not_exact_back")
    rc, out = chain(img, steps, "e5-fuse", unchanged=True)
    case("fusing the flipped game: Checking, then Not an exact dump; no run started; card diff = log only",
         rc == 0 and (peek(out, "done") & 0xFFFF) == 0 and (peek(out, "ex") & 0xFFFF) == 2)
    drop(img)
    img = card("e5b", "Emerald", "--flip")        # no Art ROM yet, so an accepted pick would change settings.ini
    sh("sh", "-c", f"printf 'last_dir=/saves\\n' > {W}/s.ini && {VI} patch {img} /pokelinksim/settings.ini {W}/s.ini")
    steps = (NAV + f",UP,w30,A,w100,DOWN,DOWN,DOWN,A,w60,@artrom_pick_flipped,DOWN,n:A,w1500,@artrom_checking,w{EXW - 1500},@artrom_not_exact,peek32:s_exact_res+0:ex,B,w60,@artrom_after_box")
    rc, out = chain(img, steps, "e5-artrom", unchanged=True)
    ini = cat(img, "/pokelinksim/settings.ini").decode("latin-1")
    case("picking the flipped game as the Art ROM: Not an exact dump box; nothing saved (card diff = log only, no art_rom=)",
         rc == 0 and "art_rom=" not in ini and (peek(out, "ex") & 0xFFFF) == 2)
    drop(img)
    img = card("e5c", "Emerald")                  # no Art ROM yet: pick the unmodified game, it is accepted and saved
    sh("sh", "-c", f"printf 'last_dir=/saves\\n' > {W}/s.ini && {VI} patch {img} /pokelinksim/settings.ini {W}/s.ini")
    steps = (NAV + f",UP,w30,A,w100,DOWN,DOWN,DOWN,A,w60,@artrom_pick_ok_list,DOWN,n:A,w{EXW},@artrom_exact_ok,peek32:s_exact_res+0:ex")
    rc, out = chain(img, steps, "e5-artrom-ok")
    ini = cat(img, "/pokelinksim/settings.ini").decode("latin-1")
    case("picking the unmodified game as the Art ROM: accepted and saved (settings.ini has art_rom=/roms/Emerald.gba)",
         rc == 0 and "art_rom=/roms/Emerald.gba" in ini and (peek(out, "ex") & 0xFFFF) == 1)
    drop(img)
    print(f"E5 CASES {good}/{total}")
    return good, total


def e4() -> tuple[int, int]:
    print("== E4 refusals")
    good, total = 0, 0

    def case(name: str, ok: bool, detail: str = "") -> None:
        nonlocal good, total
        total += 1
        good += check(name, ok, detail)

    img = card("e4a", "Emerald", mb=32)
    rc, out = chain(img, RUN + ",@fuse_needs,A,w60,@fuse_needs_after_a,peek32:s_fuse_done+0:done", "e4-needs", unchanged=True)
    case("32 MB card -> Needs ... free, A does nothing (diff = log only, no run started)", rc == 0 and (peek(out, "done") & 0xFFFF) == 0 and (peek(out, "ex") & 0xFFFF) == 2)
    drop(img)
    old = W / "old-emerald.gba"
    old.write_bytes(script_fuse("Emerald").read_bytes())
    img = card("e4s", "Emerald", "--old", str(old), mb=48)
    rc, out = chain(img, RUN + ",@fuse_short,A,w30,@fuse_delete_q,A,w120,@fuse_confirm_after_delete", "e4-short")
    case("Short by + A: delete the old file, then Confirm has room", rc == 0 and "PokeLinkSim.gba" not in ls(img, "/gba"))
    drop(img)
    old.unlink(missing_ok=True)
    img = card("e4b", "Emerald")
    sh("sh", "-c", f"printf 'last_dir=/saves\\n' > {W}/s.ini && {VI} patch {img} /pokelinksim/settings.ini {W}/s.ini")
    rc, out = chain(img, NAV + ",@fuse_needs_art", "e4-noart", unchanged=True)
    case("no Art ROM -> Fuse row Needs Art ROM (by eye)", rc == 0)
    drop(img)
    img = card("e4c", "Emerald")
    fused = script_fuse("Emerald")
    rc, out = chain(img, NAV + ",@settings_already_fused,A,w30,@fuse_already_fused,B,w30,UP,UP,w30,@settings_artrom_builtin", "e4-fused", rom=fused, unchanged=True)
    case("fused image -> row Already fused, A -> info box, Art ROM row Built in (by eye)", rc == 0)
    drop(img)
    img = card("e4d", "Emerald", "--app", "/gba/PokeLinkSim.gba")
    rc, out = chain(img, RUN + ",@fuse_rename_first,peek32:s_fuse_refused+0:ref", "e4-rename", unchanged=True)
    case("running file named PokeLinkSim.gba -> Rename this file first (diff = log only)",
         rc == 0 and (peek(out, "ref") & 0xFFFF) == 6)
    drop(img)
    img = card("e4e", "Emerald", "--old", str(VSD_GBA))
    before = cat(img, "/gba/PokeLinkSim.gba")
    rc, out = chain(img, RUN + ",@fuse_cant_replace,peek32:s_fuse_refused+0:ref", "e4-cant", unchanged=True)
    case("an artless-sized old PokeLinkSim.gba -> Can't replace that file; old file byte-identical (diff = log only)",
         rc == 0 and (peek(out, "ref") & 0xFFFF) == 7 and cat(img, "/gba/PokeLinkSim.gba") == before == VSD_GBA.read_bytes())
    drop(img)
    return good, total


def main() -> int:
    global W, SHOTS
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--shots", type=Path)
    ap.add_argument("--only", default="e2,e2b,e3,e4,e5")
    args = ap.parse_args()
    W, SHOTS = args.out.resolve(), args.shots
    W.mkdir(parents=True, exist_ok=True)
    for f in (VSD_GBA, VSD_ELF, VI):
        if not f.exists():
            print(f"fuse_e2: {f} missing")
            return 1
    for g in ("Emerald", "FireRed"):
        if not (ROM_DIR / f"{g}.gba").is_file():
            print(f"fuse_e2: missing ROM {g} (PLS_FUSE_REQUIRE: FAIL)")
            return 1
    todo = args.only.split(",")
    if "e2" in todo:
        e2()
    if "e2b" in todo:
        e2b()
    if "e3" in todo:
        g, t = e3()
        print(f"E3 CASES {g}/{t}")
    if "e4" in todo:
        g, t = e4()
        print(f"E4 CASES {g}/{t}")
    if "e5" in todo:
        e5()
    for f in W.glob("script-*.gba"):
        f.unlink()
    print("FAILS: " + (", ".join(FAILS) if FAILS else "none"))
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
