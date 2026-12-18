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

/* A blank disc as an IMD file: see disk_blank.h. The IMD track record is as disk_imd.c reads it. */
#include "core/disk_blank.h"

#include "core/rmfe_assert.h"

#include <stdbool.h>
#include <string.h>

/* IMD's track record (disk_imd.c): mode, cylinder, head (with flags), sectors, size code. */
#define IMD_MODE_FM_250K   2u /* FM at a 250 kHz clock: the 480Z's 125 kbit/s */
#define IMD_MODE_MFM_250K  5u
#define IMD_HEAD_MAP       0x40u /* a head map follows the sector map */
#define IMD_REC_COMPRESSED 0x02u /* a sector of one fill byte */
#define FILL               0xE5u /* what RM's FORMAT fills a sector with: an empty CP/M directory entry */
#define FM_SECTORS         16u   /* docs/protocol.md: RM's formats, cylinder 0 and single density */
#define FM_SIZE_CODE       0u    /* 128 bytes */
#define MFM_SECTORS        9u
#define MFM_SIZE_CODE      2u /* 512 bytes */

/* Fixed: the unit has no clock, and a date that changed would make each blank different for nothing. */
static const char header[] = "IMD 1.18: 01/01/2026 00:00:00\r\nRMFloppyEmulator blank disc\r\n\x1a";
_Static_assert(sizeof header - 1u <= DISK_BLANK_HEADER_MAX, "DISK_BLANK_HEADER_MAX is too small");

unsigned disk_blank_cylinders(disk_blank_format_t f) {
    switch (f) {
        case DISK_BLANK_SD:
        case DISK_BLANK_DD:
            return 40u;
        case DISK_BLANK_QD:
            return 80u;
    }
    RMFE_ASSERT(0);
    return 0u;
}

const char *disk_blank_label(disk_blank_format_t f) {
    switch (f) {
        case DISK_BLANK_SD:
            return "SD 40";
        case DISK_BLANK_DD:
            return "DD 40";
        case DISK_BLANK_QD:
            return "QD 80";
    }
    RMFE_ASSERT(0);
    return "";
}

disk_status_t disk_blank_header(uint8_t *buf, size_t cap, size_t *len) {
    RMFE_ASSERT(buf && len);
    size_t n = sizeof header - 1u; /* not the string's NUL */
    if (n > cap) return DISK_ERR_FULL;
    memcpy(buf, header, n);
    *len = n;
    return DISK_OK;
}

disk_status_t disk_blank_cylinder(disk_blank_format_t f, unsigned cyl, uint8_t *buf, size_t cap, size_t *len) {
    RMFE_ASSERT(buf && len);
    if (cyl >= disk_blank_cylinders(f)) return DISK_ERR_RANGE;
    bool fm = cyl == 0 || f == DISK_BLANK_SD;
    unsigned n = fm ? FM_SECTORS : MFM_SECTORS;
    size_t at = 0;
    for (unsigned side = 0; side < DISK_BLANK_SIDES; side++) {
        size_t need = 5u + n + (side ? n : 0u) + 2u * n;
        if (at + need > cap) return DISK_ERR_FULL;
        buf[at++] = (uint8_t)(fm ? IMD_MODE_FM_250K : IMD_MODE_MFM_250K);
        buf[at++] = (uint8_t)cyl;
        buf[at++] = (uint8_t)(side ? (IMD_HEAD_MAP | side) : 0u);
        buf[at++] = (uint8_t)n;
        buf[at++] = (uint8_t)(fm ? FM_SIZE_CODE : MFM_SIZE_CODE);
        for (unsigned i = 0; i < n; i++)
            buf[at++] = (uint8_t)(i + 1u);
        if (side) { /* H = 0 on side 1 too, as RM's FORMAT records it */
            memset(buf + at, 0, n);
            at += n;
        }
        for (unsigned i = 0; i < n; i++) {
            buf[at++] = IMD_REC_COMPRESSED;
            buf[at++] = FILL;
        }
    }
    *len = at;
    return DISK_OK;
}
