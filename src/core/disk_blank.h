/*
 * RMFloppyEmulator - a Raspberry Pi Pico 2 replacement for the RML 480Z's disk unit
 * Copyright (C) 2026 Daniel Jameson
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/*
 * A blank disc as an IMD file, for the menu's "new disc" (docs/sd-card.md, "Blank discs"): the layout RM's FORMAT
 * lays down, as tools/imd/make_blank.py writes it. Two sides. Cylinder 0 is FM, 16 x 128 (IMD mode 2); the others
 * MFM, 9 x 512 (mode 5), or on a single-density disc FM 16 x 128 as cylinder 0. Sector IDs 1.. in order, C the
 * cylinder, H 0 on both sides (a head map on side 1), every sector E5, stored compressed (one fill byte a sector).
 * Formatting it on the unit then goes in place (disk_imd_update), and as E5 is an empty CP/M directory, files can be
 * copied onto it without formatting it first.
 *
 * The file is made a piece at a time, so the platform can write it in short steps: the header, then each cylinder.
 */
#ifndef RMFE_CORE_DISK_BLANK_H
#define RMFE_CORE_DISK_BLANK_H

#include <stddef.h>
#include <stdint.h>

#include "core/disk.h"

typedef enum {
    DISK_BLANK_SD = 0, /* single density: 40 cylinders, FM 16 x 128 */
    DISK_BLANK_DD,     /* double density: 40 cylinders, MFM 9 x 512 after cylinder 0 */
    DISK_BLANK_QD,     /* quad density: 80 cylinders, as DD */
} disk_blank_format_t;

#define DISK_BLANK_FORMATS 3u
#define DISK_BLANK_SIDES   2u

/* The most bytes disk_blank_header and disk_blank_cylinder write: an FM cylinder, side 0 5 + 16 + 16 x 2 and
 * side 1 with its 16-byte head map as well. */
#define DISK_BLANK_HEADER_MAX   64u
#define DISK_BLANK_CYLINDER_MAX 122u

/* The format's cylinders (40 or 80), and a short name for the menu ("SD 40", "DD 40", "QD 80"). */
unsigned disk_blank_cylinders(disk_blank_format_t f);
const char *disk_blank_label(disk_blank_format_t f);

/* The IMD's header (its text line, comment and the 1A that ends it) into buf (cap bytes); *len its length.
 * DISK_ERR_FULL if it doesn't fit. */
disk_status_t disk_blank_header(uint8_t *buf, size_t cap, size_t *len);

/* Both sides of cylinder cyl, as they follow the header in the file, into buf (cap bytes); *len their length.
 * DISK_ERR_RANGE for a cylinder past the format's, DISK_ERR_FULL if it doesn't fit. */
disk_status_t disk_blank_cylinder(disk_blank_format_t f, unsigned cyl, uint8_t *buf, size_t cap, size_t *len);

#endif
