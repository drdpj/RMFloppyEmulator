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
"""The blank discs the menu makes (src/core/disk_blank.c, written by tests/blank_write) are tools/imd/make_blank.py's,
two-sided, byte for byte after the header (whose comment line names its maker).

usage: check_blank.py BLANK_WRITE MAKE_BLANK.PY
"""
import pathlib
import subprocess
import sys
import tempfile

FORMATS = {"sd": ["--cylinders", "40", "--single-density"], "dd": ["--cylinders", "40"], "qd": ["--cylinders", "80"]}


def body(data, who):
    end = data.find(b"\x1a")
    if not data.startswith(b"IMD ") or end < 0:
        sys.exit(f"{who}: not an IMD header")
    return data[end + 1:]


def main():
    blank_write, make_blank = sys.argv[1], sys.argv[2]
    failed = False
    with tempfile.TemporaryDirectory() as tmp:
        for name, args in FORMATS.items():
            ours, theirs = pathlib.Path(tmp, f"{name}-unit.imd"), pathlib.Path(tmp, f"{name}-py.imd")
            subprocess.run([blank_write, name, str(ours)], check=True)
            subprocess.run([sys.executable, "-I", make_blank, str(theirs), "--sides", "2", *args], check=True,
                           stdout=subprocess.DEVNULL)
            a, b = body(ours.read_bytes(), "blank_write"), body(theirs.read_bytes(), "make_blank.py")
            if a != b:
                at = next((i for i in range(min(len(a), len(b))) if a[i] != b[i]), min(len(a), len(b)))
                print(f"{name}: differ at byte {at} after the header ({len(a)} vs {len(b)} bytes)")
                failed = True
            else:
                print(f"{name}: the same, {len(a)} bytes after the header")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
