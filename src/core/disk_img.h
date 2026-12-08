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
 * Raw sector images (.img) of RM discs, as FlashFloppy serves them with an IMG.CFG (docs/sd-card.md): every sector's
 * data and nothing else, so the layout comes from the file's size. RM's formats (docs/protocol.md, "The drive byte";
 * the IMDs RM's FORMAT makes in MAME):
 *   - cylinder 0 is 16 x 128-byte sectors, FM, on both sides; single-density discs are like that throughout;
 *   - every other cylinder of a double- or quad-density disc is 9 x 512-byte sectors, MFM;
 *   - sector IDs run from 1 in order, C is the cylinder and H is 0 on both sides (RM's IDC records head 0 on side 1);
 *   - each side is a CP/M disc of its own, so the file holds all of side 0, cylinder 0 up, then all of side 1
 *     (FlashFloppy's "file-layout = sequential").
 * That gives six sizes, all different:
 *     single density  40 cylinders   81920 (one side)   163840 (two)
 *     double density  40 cylinders  181760              363520
 *     quad density    80 cylinders  366080              732160
 * The sectors are placed where RM's FORMAT puts them (disk_rm_format_pos), as no positions are kept.
 *
 * A save writes the track's sectors in place. The file can hold only a track of the shape above, with good data;
 * anything else (another density or sector count, an ID out of range or twice, a CRC error, a deleted mark) is
 * DISK_ERR_LAYOUT and nothing is written. A track whose sectors were laid down in another order is stored by ID, so
 * it loads back in ID order. Nothing is allocated.
 */
#ifndef RMFE_CORE_DISK_IMG_H
#define RMFE_CORE_DISK_IMG_H

#include <stdbool.h>
#include <stdint.h>

#include "core/disk.h"

#define DISK_IMG_FM_SECTORS  16u
#define DISK_IMG_FM_SIZE     128u
#define DISK_IMG_MFM_SECTORS 9u
#define DISK_IMG_MFM_SIZE    512u
#define DISK_IMG_FM_TRACK    (DISK_IMG_FM_SECTORS * DISK_IMG_FM_SIZE)   /* 2048 */
#define DISK_IMG_MFM_TRACK   (DISK_IMG_MFM_SECTORS * DISK_IMG_MFM_SIZE) /* 4608 */

typedef struct {
    disk_read_fn read;
    void *ctx;
    uint8_t cylinders, sides;
    bool mfm;           /* cylinders 1 and up are MFM (double or quad density); else all FM */
    uint32_t side_size; /* bytes of one side in the file */
} disk_img_t;

/* Opens an image of file_len bytes: DISK_ERR_FORMAT unless the size is one of RM's six. Reads nothing. */
disk_status_t disk_img_open(disk_img_t *img, disk_read_fn read, void *ctx, uint32_t file_len);

/* Loads one track side. A side or cylinder the image doesn't have loads as an empty (unformatted) track. */
disk_status_t disk_img_load(const disk_img_t *img, unsigned cyl, unsigned side, disk_track_t *out);

/* Writes a track's sectors back in place (see above): DISK_ERR_RANGE for a track the image doesn't have,
 * DISK_ERR_LAYOUT for one it can't hold, DISK_ERR_IO if a write fails. */
disk_status_t disk_img_save(const disk_img_t *img, disk_write_fn write, void *ctx, const disk_track_t *t);

#endif
