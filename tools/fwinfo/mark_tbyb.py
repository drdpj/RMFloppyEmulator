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
"""Marks the firmware in a UF2 try-before-you-buy, in place (CMakeLists.txt runs it after each build).

usage: mark_tbyb.py FILE.uf2

The image is built without the mark, so that flashed by a debugger (the .elf or .bin) it starts at once: an image
with the mark that was never confirmed isn't started by the boot ROM at an ordinary boot. The .uf2 is what goes
on by BOOTSEL or from the SD card, both of which start it with a flash update boot, and there the mark makes the
new firmware confirm itself, or the boot ROM goes back to the old one (RP2350 datasheet 5.1.17; src/pico/fw_update.c).

It sets the mark in the IMAGE_TYPE item of the IMAGE_DEF in the image's first 4 KB (datasheet 5.9), which carries
no hash or signature here. A file already marked is left as it is.
"""
import struct
import sys

UF2_MAGIC0, UF2_MAGIC1, UF2_MAGIC_END = 0x0A324655, 0x9E5D5157, 0x0AB16F30
FAMILY_ARM_S = 0xE48BFF59
BLOCK_START, BLOCK_END = 0xFFFFDED3, 0xAB123579
ITEM_IMAGE_TYPE, TBYB = 0x42, 0x8000
SCAN = 4096


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__.splitlines()[2])
    path = sys.argv[1]
    data = bytearray(open(path, "rb").read())
    # the image's first 4 KB, from its arm-s blocks, and where each payload byte is in the file
    image, where = bytearray(), []
    for at in range(0, len(data), 512):
        m0, m1, flags, addr, size, no, count, family = struct.unpack_from("<8I", data, at)
        if (m0, m1) != (UF2_MAGIC0, UF2_MAGIC1) or struct.unpack_from("<I", data, at + 508)[0] != UF2_MAGIC_END:
            sys.exit(f"{path}: not a UF2")
        if family != FAMILY_ARM_S or flags & 1 or addr - 0x10000000 != len(image) or len(image) >= SCAN:
            continue
        image += data[at + 32:at + 32 + size]
        where += range(at + 32, at + 32 + size)
    for start in range(0, len(image) - 8, 4):
        if struct.unpack_from("<I", image, start)[0] != BLOCK_START:
            continue
        item = start + 4
        while item + 4 <= len(image):
            word = struct.unpack_from("<I", image, item)[0]
            if (word & 0xFF) == 0xFF or word == BLOCK_END:
                break
            if (word & 0x7F) == ITEM_IMAGE_TYPE:
                if not (word >> 16) & TBYB:
                    marked = struct.pack("<I", word | (TBYB << 16))
                    for k in range(4):
                        data[where[item + k]] = marked[k]
                    open(path, "wb").write(data)
                return
            item += 4 * max((word >> 8) & (0xFFFF if word & 0x80 else 0xFF), 1)
    sys.exit(f"{path}: no IMAGE_DEF with an IMAGE_TYPE item in the image's first 4 KB")


if __name__ == "__main__":
    main()
