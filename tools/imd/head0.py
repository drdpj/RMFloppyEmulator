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
"""Gives side 1 of an IMD the head number RM's discs have in their sector IDs: 0, as on side 0.

usage: head0.py IN.IMD OUT.IMD

The IDC and RM's FORMAT write H = 0 in the IDs on both sides of a two-sided disc, and IMDs of real RM discs store
side 1 with a head map of zeros (head byte 0x41) (docs/protocol.md). An IMD made from a raw image by another tool
can have H = 1 there instead (cpmdw 1.10.3's convert does: drdpj/CPMDiskWrangler issue 11). This writes every
side-1 track without a head map with one of zeros, and copies everything else as it is. A track that already has a
head map is left alone.
"""
import pathlib
import sys

HEAD_MAP, CYL_MAP = 0x40, 0x80


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__.split("\n\n")[1])
    data = pathlib.Path(sys.argv[1]).read_bytes()
    i = data.index(b"\x1a") + 1
    out, changed = bytearray(data[:i]), 0
    while i < len(data):
        mode, cyl, head, n, code = data[i:i + 5]
        i += 5
        ids = data[i:i + n]
        i += n
        maps = b""
        if head & CYL_MAP:
            maps += data[i:i + n]
            i += n
        if head & HEAD_MAP:
            maps += data[i:i + n]
            i += n
        start = i
        for _ in range(n):
            kind = data[i]
            i += 1
            if kind:
                i += 1 if kind % 2 == 0 else 128 << code
        if head & 1 and not head & HEAD_MAP:
            out += bytes([mode, cyl, head | HEAD_MAP, n, code]) + ids + maps + bytes(n)
            changed += 1
        else:
            out += bytes([mode, cyl, head, n, code]) + ids + maps
        out += data[start:i]
    pathlib.Path(sys.argv[2]).write_bytes(out)
    print(f"{sys.argv[2]}: {changed} side-1 tracks given H = 0")


if __name__ == "__main__":
    main()
