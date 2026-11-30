#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# adapted from PokeDNA tools/fuse_rom.py @ce6b63d4 (find_records verbatim L76-84)
"""fuse_rom.py: put your own Gen-3 game into a copy of PokeLinkSim.

    python3 -I tools/fuse_rom.py PokeLinkSim-artless.gba GAME.gba -o OUT.gba
    python3 -I tools/fuse_rom.py --check FILE.gba

The result is one .gba that is PokeLinkSim with your game appended after it, so the screens
read their art straight from the cartridge (faster, full art). It is the same program as the
plain build; only a small record inside it is patched. The default output is PokeLinkSim.gba
in the folder of the input; if that is the input itself, pass -o.

The ROM argument must be "a dump of a cartridge you own". PokeLinkSim includes, downloads and
transmits no game data. The fused file contains a full copy of your game: keep it on your own
devices; never share or upload it.

Exit codes (shared with source/fuse_core.h): 0 ok, 1 I/O or usage, 2 not a pinned retail ROM
(or the output would overwrite an input), 3 already fused (use --force), 4 over 20 MiB,
5 not a stamped PokeLinkSim build / no single record / stamp mismatch / bad --check,
6 the record's magic occurs inside the game, 7 not a full 16 MiB file,
8 OUT exists and is not a fused PokeLinkSim (script-only), 9 a supported header but not an exact
dump (script-only).
"""
from __future__ import annotations

import argparse
import hashlib
import os
import re
import sys
import zlib

MAGIC = b"PLS_FUSE"
REC_BYTES = 24                       # magic(8) offset(4) size(4) app_len(4) app_crc(4), LE
ALIGN = 512                          # the ROM starts on a sector boundary
TAIL = 0x2400                        # 0xFF tail pad after the ROM (keeps add-on patch code out of the game)
# 20 MiB: a conservative bound below the first address where Omega FPGA registers may overlay
# the ROM window (0x09400000). No hardware has loaded a larger image; never observed.
LIMIT = 0x01400000
ROM_BYTES = 0x01000000
CART_BASE = 0x08000000
APP_TITLE = b"PokeLinkSim\x00"
TURBO_TITLE = b"PLSTURBO"
PAT_ADVICE = ("If you ever booted an older PokeLinkSim.gba with add-ons, delete "
              "/PATCH/PokeLinkSim.pat on the card before the next add-on boot.")
DEFAULT_NAME = "PokeLinkSim.gba"

# Exit codes = FcStatus in source/fuse_core.h.
OK, E_IO, E_NOT_RETAIL, E_FUSED, E_BIG, E_APP, E_MAGIC, E_SIZE = range(8)
E_OUT = 8                            # script-only (not an FcStatus): OUT exists and is not a fused PokeLinkSim
E_NOT_EXACT = 9                      # script-only: a supported header, but not an exact dump (9b-6d)
KNOWN_C = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "source", "rom_known.c")

# Same facts as source/rom_map.c (k_versions, k_retail_title); --tables-from checks the drift.
VERSIONS = {("BPEE", 0): "EMERALD", ("AXVE", 0): "RUBY", ("AXVE", 1): "RUBY",
            ("AXVE", 2): "RUBY", ("AXPE", 0): "SAPPHIRE", ("AXPE", 1): "SAPPHIRE",
            ("AXPE", 2): "SAPPHIRE", ("BPRE", 0): "FIRERED", ("BPRE", 1): "FIRERED",
            ("BPGE", 0): "LEAFGREEN", ("BPGE", 1): "LEAFGREEN"}
TITLES = {"EMERALD": b"POKEMON EMER", "RUBY": b"POKEMON RUBY", "SAPPHIRE": b"POKEMON SAPP",
          "FIRERED": b"POKEMON FIRE", "LEAFGREEN": b"POKEMON LEAF"}


class FuseError(Exception):
    """A refusal: carries the exit code (FcStatus) and the message to print."""

    def __init__(self, code: int, msg: str):
        super().__init__(msg)
        self.code = code


# --------------------------------------------------------------------------
# record helpers
# --------------------------------------------------------------------------
def find_records(blob: bytes) -> list[int]:
    """Every offset at which MAGIC occurs (any alignment)."""
    hits, start = [], 0
    while True:
        i = blob.find(MAGIC, start)
        if i < 0:
            return hits
        hits.append(i)
        start = i + 1


def locate_record(blob: bytes, what: str) -> int:
    """Offset of THE one locator record; raises unless it occurs exactly once."""
    hits = find_records(blob)
    if len(hits) != 1:
        raise FuseError(E_APP, f"{what}: need exactly one PokeLinkSim fuse record, found "
                        f"{len(hits)}. Is this a PokeLinkSim build?")
    off = hits[0]
    if off % 4 or off < 0xC0 or off + REC_BYTES > len(blob):
        raise FuseError(E_APP, f"{what}: the record at 0x{off:X} is misaligned, inside the "
                        "header or truncated; this is not a PokeLinkSim build.")
    return off


def read_record(blob: bytes, rec: int) -> tuple[int, int, int, int]:
    """(offset, size, app_len, app_crc), little-endian."""
    return tuple(int.from_bytes(blob[rec + 8 + 4 * i:rec + 12 + 4 * i], "little")
                 for i in range(4))  # type: ignore[return-value]


def write_record(buf: bytearray, rec: int, off: int, size: int) -> None:
    buf[rec + 8:rec + 12] = off.to_bytes(4, "little")
    buf[rec + 12:rec + 16] = size.to_bytes(4, "little")


def app_crc(blob: bytes, rec: int) -> int:
    """CRC32 of the app with the 16 bytes after the magic read as zero."""
    masked = bytearray(blob)
    masked[rec + 8:rec + 24] = bytes(16)
    return zlib.crc32(bytes(masked)) & 0xFFFFFFFF


def check_title(blob: bytes) -> None:
    title = bytes(blob[0xA0:0xAC])
    if title.startswith(TURBO_TITLE):
        raise FuseError(E_APP, "This is the 1-Tap launcher; it draws no ROM art. Use PokeLinkSim-artless.gba.")
    if title != APP_TITLE:
        raise FuseError(E_APP, "The first file is not a PokeLinkSim build (title mismatch).")


# --------------------------------------------------------------------------
# ROM identity (port of rom_identify in source/rom_map.c)
# --------------------------------------------------------------------------
def is_retail(hdr: bytes) -> bool:
    """True only for a pinned retail build: fixed byte, code+version, title."""
    if len(hdr) < 0xC0 or hdr[0xB2] != 0x96:
        return False
    kind = VERSIONS.get((bytes(hdr[0xAC:0xB0]).decode("latin-1"), hdr[0xBC]))
    return kind is not None and bytes(hdr[0xA0:0xAC]) == TITLES[kind]


def load_known(c_path: str = KNOWN_C) -> dict[tuple[str, int], tuple[int, bytes]]:
    """(code, rev) -> (crc32, sha1) parsed from source/rom_known.c, the one table (never a copy).

    Parses the table body only and cross-checks the row count against the row openers and the
    provenance tags; a row the pattern cannot read raises FuseError(E_IO), never a silent drop."""
    text = open(c_path, encoding="utf-8").read()
    start, end = text.find("k_known[] = {"), text.find("#define K_NKNOWN")
    if start < 0 or end < start:
        raise FuseError(E_IO, f"{c_path}: known-dump table not found")
    body = text[start:end]
    rows = re.findall(r'\{\s*"(\w{4})",\s*(\d+),\s*0x([0-9A-Fa-f]{8})[uU]?,\s*\{([^}]*)\}', body)
    openers = len(re.findall(r'\{\s*"\w{4}"', body))
    tags = len(re.findall(r'/\* (?:own dump|public reference) \*/', body))
    known = {}
    for code, rev, crc, sha in rows:
        digest = bytes(int(b, 16) for b in re.findall(r"0x([0-9A-Fa-f]{2})", sha))
        if len(digest) != 20:
            raise FuseError(E_IO, f"{c_path}: a row of the table has a bad SHA-1 length")
        known[(code, int(rev))] = (int(crc, 16), digest)
    if not (len(rows) == openers == tags == len(known)):
        raise FuseError(E_IO, f"{c_path}: the known-dump table did not parse row for row")
    return known


def check_exact(rom: bytes) -> None:
    """9b-6d: after the size and header checks, the whole file must be a row of the table."""
    key = (bytes(rom[0xAC:0xB0]).decode("latin-1"), rom[0xBC])
    row = load_known().get(key)
    crc = zlib.crc32(rom) & 0xFFFFFFFF
    if row is None or row != (crc, hashlib.sha1(rom).digest()):
        raise FuseError(E_NOT_EXACT, f"Not an exact dump (file CRC32 {crc:08X}).\n"
                        "Use an unmodified dump of your own cartridge.")


def check_tables(c_path: str) -> int:
    """Drift guard: the tables above must equal the ones in rom_map.c; the known-dump table must
    list only supported revisions."""
    text = open(c_path, encoding="utf-8").read()
    rows = re.findall(r'\{\s*"(\w{4})",\s*(\d+),\s*ROM_(\w+),', text)
    titles = re.findall(r'\[ROM_(\w+)\]\s*=\s*"([^"]{12})"', text)
    got_v = {(c, int(v)): k for c, v, k in rows}
    got_t = {k: t.encode() for k, t in titles}
    if got_v != VERSIONS or got_t != TITLES:
        print(f"fuse_rom: tables DRIFT from {c_path}", file=sys.stderr)
        return E_IO
    known_c = os.path.join(os.path.dirname(os.path.abspath(c_path)), "rom_known.c")
    if not set(load_known(known_c)) <= set(VERSIONS):
        print(f"fuse_rom: {known_c} lists a revision rom_map.c does not support", file=sys.stderr)
        return E_IO
    print("tables match rom_map.c")
    return OK


# --------------------------------------------------------------------------
# plan (the order mirrors fuse_plan + the cart's stream, so exit codes agree)
# --------------------------------------------------------------------------
def load_app(path: str, force: bool) -> tuple[bytearray, int]:
    """Return (the clean app image, rec offset); raises the refusal for a bad input."""
    blob = bytearray(open(path, "rb").read())
    rec = locate_record(bytes(blob), os.path.basename(path))
    check_title(bytes(blob))
    off, size, app_len, _crc = read_record(bytes(blob), rec)
    if off or size:
        if not force:
            raise FuseError(E_FUSED, f"{os.path.basename(path)} is already fused. Fuse from the "
                            "plain PokeLinkSim build, or pass --force to start over from this file.")
        if not (rec + REC_BYTES <= app_len < off <= len(blob)):
            raise FuseError(E_APP, "--force: the record's stamp does not fit this file.")
        del blob[app_len:]
        write_record(blob, rec, 0, 0)
    _off, _size, app_len, crc = read_record(bytes(blob), rec)
    if app_len == 0 or app_len != len(blob):
        raise FuseError(E_APP, "Unstamped or altered build: the stamped length does not match the file.")
    if crc != app_crc(bytes(blob), rec):
        raise FuseError(E_APP, "Altered build: the stamp CRC does not match the file.")
    return blob, rec


def load_rom(path: str) -> bytes:
    size = os.path.getsize(path)
    if size != ROM_BYTES:
        raise FuseError(E_SIZE, "Trimmed dump: use the full 16 MiB file.")
    rom = open(path, "rb").read()
    if not is_retail(rom[:0xC0]):
        raise FuseError(E_NOT_RETAIL, "That file is not a supported unmodified Gen-3 game "
                        "(Ruby, Sapphire, Emerald, FireRed or LeafGreen).")
    return rom


def default_out(app_path: str) -> str:
    return os.path.join(os.path.dirname(os.path.abspath(app_path)), DEFAULT_NAME)


def same_file(a: str, b: str) -> bool:
    if os.path.exists(a) and os.path.exists(b):
        return os.path.samefile(a, b)
    return os.path.realpath(a) == os.path.realpath(b)


def fuse(app_path: str, rom_path: str, out_path: str | None, force: bool) -> int:
    for p in (app_path, rom_path):
        if not os.path.isfile(p):
            raise FuseError(E_IO, f"input not found: {p}")
    out = out_path or default_out(app_path)
    if same_file(out, app_path) or same_file(out, rom_path):
        raise FuseError(E_IO, f"The output {os.path.basename(out)} would overwrite an input; pass -o with another name.")
    partial = out[:-4] + ".partial.gba" if out.endswith(".gba") else out + ".partial.gba"
    if same_file(partial, app_path) or same_file(partial, rom_path):
        raise FuseError(E_IO, f"The temporary file {os.path.basename(partial)} would overwrite an input; pass -o with another name.")
    app, rec = load_app(app_path, force)
    app_len = len(app)
    rom = load_rom(rom_path)
    rom_off = (app_len + ALIGN - 1) // ALIGN * ALIGN
    total = rom_off + ROM_BYTES + TAIL
    if total > LIMIT:
        raise FuseError(E_BIG, "The image would be over 20 MiB; this PokeLinkSim build is too large to fuse.")
    if MAGIC in rom:
        raise FuseError(E_MAGIC, "The game file contains PokeLinkSim's record marker; it cannot be fused.")
    check_exact(rom)   # last refusal: size (7), header (2), marker (6) first, then the exact-dump class
    write_record(app, rec, rom_off, ROM_BYTES)
    image = bytes(app) + b"\xff" * (rom_off - app_len) + rom + b"\xff" * TAIL
    guard_out(out)
    write_verified(out, partial, image, rec, rom_off, rom)
    report(out, image, rom_off)
    return OK


def guard_out(out: str) -> None:
    """An existing OUT is replaced only when it is itself a fused PokeLinkSim."""
    if not os.path.lexists(out):
        return
    try:
        if not os.path.isfile(out):
            raise FuseError(E_OUT, "not a file")
        blob = open(out, "rb").read()
        rec = locate_record(blob, os.path.basename(out))
        check_title(blob)
        off, size, _app_len, _crc = read_record(blob, rec)
        if not (off or size):
            raise FuseError(E_OUT, "not fused")
        check_only(out, quiet=True)
    except (FuseError, OSError):
        name = os.path.basename(out)
        raise FuseError(E_OUT, f"{name} is already there and is not a fused copy (an older PokeLinkSim "
                        "release?). Rename or move it, or pass -o.") from None


def write_verified(out: str, partial: str, image: bytes, rec: int, rom_off: int, rom: bytes) -> None:
    try:
        with open(partial, "wb") as fh:
            fh.write(image[:4096])
            if os.environ.get("PLS_FUSE_TEST_FAIL_WRITE") == "1":
                raise OSError("injected write failure")
            fh.write(image[4096:])
        back = open(partial, "rb").read()
        if os.environ.get("PLS_FUSE_TEST_CORRUPT") == "1":
            back = back[:-1] + bytes([back[-1] ^ 1])
        problems = []
        if back != image:
            problems.append("the written file differs from what was built")
        if find_records(back) != [rec]:
            problems.append("the record is not unique in the output")
        if back[rom_off:rom_off + ROM_BYTES] != rom:
            problems.append("the appended game does not match its source")
        if problems:
            raise FuseError(E_IO, "VERIFY FAILED: " + "; ".join(problems))
        os.replace(partial, out)
    finally:
        if os.path.exists(partial):
            os.unlink(partial)


def report(out: str, image: bytes, rom_off: int) -> None:
    total = len(image)
    print(f"FUSED -> {out}")
    print(f"  size       : {total:,} bytes ({total / 2**20:.2f} MiB)")
    print(f"  ROM offset : 0x{rom_off:08X}")
    print(f"  cart range : 0x{CART_BASE:08X} .. 0x{CART_BASE + total - 1:08X}")
    print(f"CRC32: {zlib.crc32(image) & 0xFFFFFFFF:08X}")
    print(f"SHA-256: {hashlib.sha256(image).hexdigest()}")
    print("This file contains your game. Keep it on your own devices; never share or upload it.")
    print(PAT_ADVICE)


# --------------------------------------------------------------------------
# check
# --------------------------------------------------------------------------
def check_only(path: str, quiet: bool = False) -> int:
    if not os.path.isfile(path):
        raise FuseError(E_IO, f"file not found: {path}")
    blob = open(path, "rb").read()
    rec = locate_record(blob, os.path.basename(path))
    check_title(blob)
    off, size, app_len, crc = read_record(blob, rec)
    problems = []
    if off == 0 and size == 0:
        if app_len != len(blob) or crc != app_crc(blob, rec):
            raise FuseError(E_APP, "not fused, but the stamp does not match the file")
        if not quiet:
            print("not fused, record found once, stamp ok")
        return OK
    if app_len < rec + REC_BYTES or app_len > off or crc != app_crc(blob[:app_len], rec):
        problems.append("stamp does not match the app part")
    if off % ALIGN or size != ROM_BYTES:
        problems.append("offset not 512-aligned or size not 16 MiB")
    if off + size + TAIL != len(blob) or off + size > len(blob):
        problems.append("total length does not equal offset + size + tail pad")
    elif (blob[app_len:off] != b"\xff" * (off - app_len)) or blob[off + size:] != b"\xff" * TAIL:
        problems.append("pad or tail pad is not all 0xFF")
    if not is_retail(blob[off:off + 0xC0]):
        problems.append("embedded game header is not a pinned retail one")
    if problems:
        raise FuseError(E_APP, "--check: " + "; ".join(problems))
    if not quiet:
        print(f"fused, record found once, stamp ok, layout ok, tail pad ok ({len(blob):,} bytes)")
    return OK


class Parser(argparse.ArgumentParser):
    def error(self, message: str):  # usage errors are exit 1, not argparse's 2 (2 = FcStatus)
        self.print_usage(sys.stderr)
        print(f"fuse_rom: {message}", file=sys.stderr)
        sys.exit(E_IO)


def main(argv: list[str] | None = None) -> int:
    ap = Parser(description="Put your own Gen-3 game into a copy of PokeLinkSim.",
                epilog="The result contains your game. Keep it on your own devices; "
                       "never share or upload it.")
    ap.add_argument("app", nargs="?", help="PokeLinkSim-artless.gba (the plain build)")
    ap.add_argument("rom", nargs="?", help="a dump of a cartridge you own")
    ap.add_argument("-o", "--output", help=f"output file (default {DEFAULT_NAME} beside the input)")
    ap.add_argument("--check", metavar="FILE.GBA", help="verify a PokeLinkSim image or a fused one")
    ap.add_argument("--force", action="store_true", help="start over from an already fused file")
    ap.add_argument("--tables-from", metavar="rom_map.c", help="self-check the built-in tables")
    a = ap.parse_args(argv)
    try:
        if a.tables_from:
            return check_tables(a.tables_from)
        if a.check:
            if a.app or a.rom or a.output:
                ap.error("--check takes no other arguments")
            return check_only(a.check)
        if not (a.app and a.rom):
            ap.error("need APP.gba and GAME.gba (or --check FILE.gba)")
        return fuse(a.app, a.rom, a.output, a.force)
    except FuseError as exc:
        print(f"fuse_rom: {exc}", file=sys.stderr)
        return exc.code
    except OSError as exc:
        print(f"fuse_rom: {exc}", file=sys.stderr)
        return E_IO


if __name__ == "__main__":
    sys.exit(main())
