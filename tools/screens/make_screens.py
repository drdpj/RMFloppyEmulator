#!/usr/bin/env python3
# RMFloppyEmulator - a Raspberry Pi Pico 2 replacement for the RML 480Z's disk unit
# Copyright (C) 2026 Daniel Jameson
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.
"""Makes docs/images/screens/*.png, the documents' pictures of the displays, by running the menu's own code
(tools/screens/screens.c, which the test build makes). Each pixel of the TFT is 2 across, and
of the OLED 4, in a dark frame.

usage: make_screens.py SCREENS_PROGRAM [--check]

--check writes nothing: it fails if a picture isn't what the menu shows now, so the documents keep up with it (the
test build's screens_check).
"""
import argparse
import pathlib
import struct
import subprocess
import sys
import tempfile
import zlib

OUT = pathlib.Path(__file__).resolve().parents[2] / "docs" / "images" / "screens"
FRAME, FRAME_RGB = 12, bytes((38, 38, 42))


def picture(ppm):
    """(width, height, RGB rows) of a PPM, scaled and framed."""
    magic, size, _, px = ppm.split(b"\n", 3)
    w, h = map(int, size.split())
    if magic != b"P6" or len(px) != w * h * 3:
        sys.exit("not the picture expected from screens.c")
    scale = 4 if w == 128 else 2
    side, full = FRAME_RGB * FRAME, w * scale + 2 * FRAME
    rows = [FRAME_RGB * full] * FRAME
    for y in range(h):
        line = px[y * w * 3:(y + 1) * w * 3]
        rows += [side + b"".join(line[x:x + 3] * scale for x in range(0, len(line), 3)) + side] * scale
    rows += [FRAME_RGB * full] * FRAME
    return full, len(rows), rows


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


def png(w, h, rows):
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(b"".join(b"\0" + r for r in rows), 9)) + chunk(b"IEND", b""))


def pixels(data):
    """What a PNG made by png() holds, whatever zlib packed it."""
    at, idat, head = 8, b"", b""
    while at < len(data):
        n = struct.unpack(">I", data[at:at + 4])[0]
        kind, body = data[at + 4:at + 8], data[at + 8:at + 8 + n]
        head, idat = (body if kind == b"IHDR" else head), idat + (body if kind == b"IDAT" else b"")
        at += 12 + n
    return head, zlib.decompress(idat)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("program", type=pathlib.Path)
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run([args.program.resolve(), tmp], check=True)
        made = {p.stem + ".png": png(*picture(p.read_bytes())) for p in sorted(pathlib.Path(tmp).glob("*.ppm"))}
    if not made:
        sys.exit("screens.c drew nothing")
    if not args.check:
        OUT.mkdir(parents=True, exist_ok=True)
        for name, data in made.items():
            (OUT / name).write_bytes(data)
        print(f"{len(made)} pictures in {OUT}")
        return
    there = {p.name for p in OUT.glob("*.png")}
    wrong = sorted(there ^ made.keys()) + [n for n in sorted(there & made.keys())
                                           if pixels((OUT / n).read_bytes()) != pixels(made[n])]
    if wrong:
        sys.exit(f"docs/images/screens isn't what the menu shows now: {', '.join(wrong)}. Look at the change, then run"
                 " tools/screens/make_screens.py")
    print(f"{len(made)} pictures are as the menu draws them")


if __name__ == "__main__":
    main()
