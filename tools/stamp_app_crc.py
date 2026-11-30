#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""stamp_app_crc.py IMAGE: write PokeLinkSim's own length and CRC32 into its fuse record.

Runs in the Makefile's `%.gba : %.elf` rule right after gbafix, for every image. It finds
the single 24-byte locator record (magic, offset, size, app_len, app_crc), writes `app_len`
= the file length and `app_crc` = CRC32 (zlib) over [0, app_len) with the 16 bytes after the
magic read as zero, so stamping twice gives the same file. The cart refuses to fuse an image
whose bytes no longer match the stamp (an Omega add-on boot patches the running image).

It fails (exit 1, no output written) if the record is missing or doubled, already holds a
fused offset/size, or if the CRC equals an address the add-on patcher rewrites:
    stamp: CRC collides with an add-on patch constant; rebuild with: make clean; make PLS_STAMP_SALT=1
The CRC covers PokeLinkSim's own image only; no ROM data is ever read here.
"""
from __future__ import annotations

import os
import sys
import zlib

MAGIC = b"PLS_FUSE"
REC_BYTES = 24
ZERO_FROM, ZERO_TO = 8, 24          # record bytes read as zero when computing the CRC
PATCH_CONSTANTS = (0x03007FFC, 0x03FFFFFC)
COLLIDE_MSG = ("stamp: CRC collides with an add-on patch constant; "
               "rebuild with: make clean; make PLS_STAMP_SALT=1")


class StampError(Exception):
    """Anything that must stop the stamp with a clear message."""


def find_record(blob: bytes) -> int:
    """File offset of the one record; raises unless the magic occurs exactly once."""
    hits, start = [], 0
    while True:
        i = blob.find(MAGIC, start)
        if i < 0:
            break
        hits.append(i)
        start = i + 1
    if len(hits) != 1:
        raise StampError(f"expected exactly one locator record, found {len(hits)}")
    rec = hits[0]
    if rec % 4 or rec < 0xC0 or rec + REC_BYTES > len(blob):
        raise StampError(f"record at 0x{rec:X} is misaligned, inside the header or truncated")
    return rec


def app_crc(blob: bytes, rec: int) -> int:
    """CRC32 over the whole image with the record's last 16 bytes read as zero."""
    masked = bytearray(blob)
    masked[rec + ZERO_FROM:rec + ZERO_TO] = bytes(ZERO_TO - ZERO_FROM)
    return zlib.crc32(bytes(masked)) & 0xFFFFFFFF


def stamp(blob: bytes) -> bytes:
    """Return the image with app_len/app_crc written."""
    rec = find_record(blob)
    if blob[rec + 8:rec + 16] != bytes(8):
        raise StampError("the record already holds a fused offset/size; stamp a clean build")
    crc = app_crc(blob, rec)
    if crc in PATCH_CONSTANTS:
        raise StampError(COLLIDE_MSG)
    out = bytearray(blob)
    out[rec + 16:rec + 20] = len(blob).to_bytes(4, "little")
    out[rec + 20:rec + 24] = crc.to_bytes(4, "little")
    return bytes(out)


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print("usage: stamp_app_crc.py IMAGE", file=sys.stderr)
        return 1
    path = argv[1]
    try:
        with open(path, "rb") as fh:
            blob = fh.read()
        stamped = stamp(blob)
        tmp = path + ".tmp"
        with open(tmp, "wb") as fh:
            fh.write(stamped)
        os.replace(tmp, path)
    except (StampError, OSError) as exc:
        print(f"stamp: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
