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
"""Puts the firmware on the bench's Pico 2 the way a unit has it since 1.5.0: the partition table, then the firmware
in a slot (docs/firmware.md, docs/testing.md "Firmware updates"), through the probe.

usage: install_slots.py BUILD_DIR [--slot a|b] [--leave-tbyb]

It writes BUILD_DIR's rmfloppyemulator-partitions.bin at the flash's start, rmfloppyemulator.bin at the slot's
start (A by default), erases the other slot's first sector (so it holds no firmware), and starts the chip with a
whole-chip reset (run_on_target.py, RESET_CHIP). The settings sector at the flash's end is left alone.

The firmware is marked try-before-you-buy. Written by the debugger it hasn't been through the boot ROM's buy, so
its mark is still set, which a unit's firmware never has once installed (BOOTSEL or an update confirm it). Left so,
an update that is never confirmed would not fall back to it: the boot ROM prefers an image without the mark, and
between two with it the newer. So the mark is cleared in the copy written, as the buy clears it in the flash
(RP2350 datasheet 5.1.17), unless --leave-tbyb.

Flashing anything else at the flash's start (run_on_target.py, the HIL scripts, the plain openocd line in
CLAUDE.md) overwrites the partition table: run this again afterwards to put the unit back as it was.
"""
import argparse
import json
import pathlib
import re
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from run_on_target import OPENOCD, RESET_CHIP  # noqa: E402

FLASH = 0x10000000
SECTOR = 4096
PT_BYTES = 0x2000  # picotool puts the first partition after the table's 8 KB

# RP2350 datasheet 5.9: the picobin block, and its IMAGE_TYPE item's flags (top half of its first word)
BLOCK_START, BLOCK_END = 0xFFFFDED3, 0xAB123579
ITEM_IMAGE_TYPE = 0x42
IMAGE_TYPE_TBYB = 0x8000


def slots(build):
    """[(start, size)] of the partitions, from src/pico/partitions.json, checked against the table picotool made."""
    spec = json.loads((pathlib.Path(__file__).resolve().parents[2] / "src/pico/partitions.json").read_text())
    pt = (build / "rmfloppyemulator-partitions.bin").read_bytes()
    words = set(struct.unpack_from(f"<{len(pt) // 4}I", pt))
    out, at = [], PT_BYTES
    for p in spec["partitions"]:
        m = re.fullmatch(r"(\d+)K", p["size"])
        if not m:
            sys.exit(f"partitions.json: can't read size {p['size']!r}")
        size = int(m.group(1)) * 1024
        first, last = at // SECTOR, (at + size) // SECTOR - 1
        if not any((w & 0x1FFF) == first and ((w >> 13) & 0x1FFF) == last for w in words):
            sys.exit(f"the partition table doesn't have {p['name']} at sectors {first}-{last}: is the build current?")
        out.append((at, size))
        at += size
    return out


def cleared_tbyb(image):
    """The image with the try-before-you-buy mark of its IMAGE_DEF cleared: the first block in its first 4 KB with
    an IMAGE_TYPE item."""
    data = bytearray(image)
    for at in range(0, min(len(data), SECTOR) - 8, 4):
        if struct.unpack_from("<I", data, at)[0] != BLOCK_START:
            continue
        item = at + 4
        while item + 4 <= len(data):
            word = struct.unpack_from("<I", data, item)[0]
            if (word & 0xFF) == 0xFF or word == BLOCK_END:  # LAST: no IMAGE_TYPE in this block
                break
            size = (word >> 8) & (0xFFFF if word & 0x80 else 0xFF)  # the type's top bit: a two-byte size
            if (word & 0x7F) == ITEM_IMAGE_TYPE:
                if not (word >> 16) & IMAGE_TYPE_TBYB:
                    return bytes(data)  # not marked
                struct.pack_into("<I", data, item, word & ~(IMAGE_TYPE_TBYB << 16))
                return bytes(data)
            item += 4 * max(size, 1)
    sys.exit("no IMAGE_DEF with an IMAGE_TYPE item in the firmware's first 4 KB")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("build", type=pathlib.Path)
    ap.add_argument("--slot", choices=("a", "b"), default="a")
    ap.add_argument("--leave-tbyb", action="store_true", help="write the firmware as built, its mark still set")
    args = ap.parse_args()

    (a_start, a_size), (b_start, b_size) = slots(args.build)
    start, other = (a_start, b_start) if args.slot == "a" else (b_start, a_start)
    image = (args.build / "rmfloppyemulator.bin").read_bytes()
    if len(image) > min(a_size, b_size):
        sys.exit(f"the firmware is {len(image)} bytes: more than a slot holds")
    if not args.leave_tbyb:
        image = cleared_tbyb(image)

    with tempfile.TemporaryDirectory() as tmp:
        fw = pathlib.Path(tmp) / "firmware.bin"
        fw.write_bytes(image)
        pt = args.build / "rmfloppyemulator-partitions.bin"
        program = (f"targets rp2350.dap.core0; halt; "
                   f"flash erase_address 0x{FLASH:08x} 0x{PT_BYTES:x}; "
                   f"flash write_image {{{pt}}} 0x{FLASH:08x} bin; "
                   f"flash erase_address 0x{FLASH + other:08x} 0x{SECTOR:x}; "
                   f"flash write_image erase {{{fw}}} 0x{FLASH + start:08x} bin; "
                   f"verify_image {{{pt}}} 0x{FLASH:08x} bin; "
                   f"verify_image {{{fw}}} 0x{FLASH + start:08x} bin")
        cmds = ["init", program, "catch {%s}" % RESET_CHIP, "sleep 100", "catch {targets rp2350.dap.core0; resume}",
                "exit"]
        r = subprocess.run(OPENOCD + [a for c in cmds for a in ("-c", c)], capture_output=True, text=True,
                           timeout=180)
        if r.returncode != 0:
            sys.stderr.write(r.stderr[-3000:])
            sys.exit("OpenOCD couldn't write the flash (is another OpenOCD running? see docs/testing.md)")
    print(f"partition table at 0x{FLASH:08x}; firmware ({len(image)} bytes"
          f"{', try-before-you-buy mark cleared' if not args.leave_tbyb else ''}) in slot {args.slot.upper()} "
          f"at 0x{FLASH + start:08x}; slot {'B' if args.slot == 'a' else 'A'} emptied; started")


if __name__ == "__main__":
    main()
