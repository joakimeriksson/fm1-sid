#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The GoatTracker songs saved in FM-1 SID's slots, as plain .sng files.

FM-1 SID on fm1-dock keeps a saved song in fm1-dock's preset banks: bank 1 + 3 * slot + k (k = 0..2), the
record a 32-byte head ("GT2SLOT1", u32 len, crc, slot, seq, name[8]; firmware/store.c) and then the .sng.

    # from the FM-1 / SMK-37 over USB, with fm1-dock's tree next to this one:
    uv run --with python-rtmidi ../fm1-dock/tools/dock.py bank-get "FM-1 SID" -o songs.hbk
    python3 tools/sng_export.py songs.hbk [OUTDIR]        -> OUTDIR/slot00-NAME.sng ...
"""
import re
import struct
import sys
import zlib
from pathlib import Path

HEAD = 32


def banks_of(hbk):
    """a .hbk's banks of FM-1 SID: {idx: bytes} (fm1-dock's tools/hbdeploy.py hbk_pack format 1)"""
    if hbk[:4] != b"HBKF" or struct.unpack_from("<H", hbk, 4)[0] != 1:
        raise SystemExit("not an fm1-dock preset file (.hbk, format 1)")
    n, at, out = struct.unpack_from("<H", hbk, 6)[0], 16, {}
    for _ in range(n):
        name = hbk[at:at + 24].split(b"\0")[0].decode("latin-1")
        idx, _, _, size, crc = struct.unpack_from("<HHIII", hbk, at + 24)
        data = hbk[at + 40:at + 40 + size]
        if zlib.crc32(data) != crc:
            raise SystemExit(f"bank {idx} of {name}: bad CRC")
        if name == "FM-1 SID":
            out[idx] = data
        at += 40 + size
    return out


def songs(banks):
    """-> [(slot, name, sng bytes)]"""
    out = []
    for slot in range(16):
        b0 = banks.get(1 + 3 * slot)
        if not b0 or len(b0) < HEAD or b0[:8] != b"GT2SLOT1":
            continue
        ln, crc = struct.unpack_from("<II", b0, 8)
        rec = b"".join(banks.get(1 + 3 * slot + k, b"") for k in range(3))
        sng = rec[HEAD:HEAD + ln]
        if len(sng) != ln:
            print(f"slot {slot}: cut short ({len(sng)} of {ln} bytes), skipped", file=sys.stderr)
            continue
        if zlib.crc32(sng) != crc:          # (firmware/store.c's CRC is the usual CRC-32 over the .sng)
            print(f"slot {slot}: CRC differs, written anyway", file=sys.stderr)
        name = sng[4:36].split(b"\0")[0].decode("latin-1").strip() or b0[28:36].split(b"\0")[0].decode("latin-1")
        out.append((slot, name, sng))
    return out


if __name__ == "__main__":
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    outdir = Path(sys.argv[2] if len(sys.argv) > 2 else ".")
    outdir.mkdir(parents=True, exist_ok=True)
    found = songs(banks_of(Path(sys.argv[1]).read_bytes()))
    for slot, name, sng in found:
        p = outdir / f"slot{slot:02d}-{re.sub(r'[^A-Za-z0-9_-]+', '_', name) or 'song'}.sng"
        p.write_bytes(sng)
        print(f"{p}: {name!r}, {len(sng)} bytes")
    if not found:
        print("no saved songs in it")
