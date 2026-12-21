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
"""Write an 8-inch CP/M disc as the 480Z's CP/M has it, as an IMD, with files on it.

usage: make_8inch.py sd|dd OUT.IMD [--test-text] [FILE ...]

The layouts (docs/protocol.md, "8-inch drives"), both single-sided, 77 cylinders, sector IDs 1-26 in order:
  sd: FM 26 x 128 on every track (IMD mode 0), the IBM 3740 CP/M disc: 1K blocks, 64 directory entries, 2
      reserved tracks, the 6:1 skew done by the 480Z's BIOS.
  dd: track 0 FM 26 x 128 (mode 0, E5), tracks 1-76 MFM 26 x 256 (mode 3): 2K blocks, 128 directory entries, 2
      reserved tracks, and no skew in the BIOS: the IDC lays the 256-byte sectors down in pairs, logical sector s
      at ID 6 * (s / 2) mod 26 + 1 + s mod 2 [IDC3 table 09eb].
The CP/M filesystem is made with cpmdw (Disk Wrangler's command-line tool, which must be on the PATH): sd with its
built-in ibm-3740 format, dd with the diskdef below. --test-text adds TEST.TXT, 150 numbered lines of text (10351
bytes with its ^Z), which spans several tracks of either layout. The FILEs are added after it, in the order given.
The same arguments always make the same image.
"""
import argparse
import pathlib
import subprocess
import tempfile

TRACKS, SECTORS = 77, 26


def dd_diskdef():
    skew = [6 * (s // 2) % SECTORS + s % 2 for s in range(SECTORS)]  # the IDC's pairs, IDs from 0
    return ("diskdef rm-8dd\n  seclen 256\n  tracks 77\n  sectrk 26\n  blocksize 2048\n  maxdir 128\n"
            f"  skewtab {','.join(map(str, skew))}\n  boottrk 2\n  os 2.2\nend\n")


def test_text():
    lines = (f"8-inch test line {i:04d}: the quick brown fox jumps over the lazy dog.\r\n" for i in range(150))
    return "".join(lines).encode() + b"\x1a"


def track(mode, cyl, code, data):
    size = 128 << code
    assert len(data) == SECTORS * size
    out = bytes([mode, cyl, 0, SECTORS, code]) + bytes(range(1, SECTORS + 1))
    for i in range(SECTORS):
        out += b"\x01" + data[i * size:(i + 1) * size]
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("density", choices=("sd", "dd"))
    ap.add_argument("out", type=pathlib.Path)
    ap.add_argument("--test-text", action="store_true")
    ap.add_argument("files", nargs="*", type=pathlib.Path)
    a = ap.parse_args()
    with tempfile.TemporaryDirectory(prefix="make_8inch-") as tmp:
        tmp = pathlib.Path(tmp)
        raw = tmp / "disc.raw"
        if a.density == "sd":
            fmt = ["-f", "ibm-3740"]
        else:
            (tmp / "rm8dd.diskdefs").write_text(dd_diskdef())
            fmt = [f"--diskdefs={tmp / 'rm8dd.diskdefs'}", "-f", "rm-8dd"]
        files = []
        if a.test_text:
            (tmp / "TEST.TXT").write_bytes(test_text())
            files.append(tmp / "TEST.TXT")
        files += [f.resolve() for f in a.files]
        subprocess.run(["cpmdw", *fmt, "new", str(raw), f"--format={fmt[-1]}", "--container=raw"], check=True,
                       stdout=subprocess.DEVNULL)
        if files:
            subprocess.run(["cpmdw", *fmt, "put", str(raw), *map(str, files), "0:"], check=True,
                           stdout=subprocess.DEVNULL)
        data = raw.read_bytes()
    per_track = SECTORS * (128 if a.density == "sd" else 256)
    if len(data) != TRACKS * per_track:
        raise SystemExit(f"cpmdw made {len(data)} bytes, not {TRACKS * per_track}")
    out = bytearray(b"IMD 1.18: 01/01/2026 00:00:00\r\nRMFloppyEmulator 8-inch " + a.density.encode()
                    + b" disc (tools/imd/make_8inch.py)\r\n\x1a")
    for c in range(TRACKS):
        if a.density == "sd":
            out += track(0, c, 0, data[c * per_track:(c + 1) * per_track])
        elif c == 0:
            out += track(0, 0, 0, b"\xe5" * SECTORS * 128)  # the FM track 0 of every 8-inch disc
        else:
            out += track(3, c, 1, data[c * per_track:(c + 1) * per_track])
    a.out.write_bytes(out)
    print(f"{a.out}: 8-inch {a.density}, {TRACKS} cylinders, one side, {len(out)} bytes")


if __name__ == "__main__":
    main()
