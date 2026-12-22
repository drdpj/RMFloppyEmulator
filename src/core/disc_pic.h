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
 * The picture of a drive's disc on the TFT's home screen (core/ui.h): a 5.25" disc in its sleeve, seen from above, its
 * hub, index hole and sheen turned to `angle`, and in the head slot the head, over the track it is on. The notch in
 * the sleeve's side is covered on a write-protected disc. An empty drive is an outline with a slot, and while the card
 * is on USB one PC takes the place of both drives, its screen lit while it reads or writes the card. Drawn a row at a
 * time as colour numbers, which the platform turns into the display's colours (by the light, too: pico/panel.c).
 * Whole numbers only, and nothing is allocated.
 */
#ifndef RMFE_CORE_DISC_PIC_H
#define RMFE_CORE_DISC_PIC_H

#include <stdbool.h>
#include <stdint.h>

#define DISC_PIC_SIZE     64u /* pixels each way, its margin included */
#define DISC_PIC_ANGLES   24u /* a turn, clockwise */
#define DISC_PIC_HEAD_MAX 12u /* the head's travel in pixels: 0 the outermost track, this the innermost */

typedef enum {
    DISC_PIC_EMPTY = 0,
    DISC_PIC_WITH_DISC,
    /* One PC halfway down the two drives' pictures, one above the other: its top half at the bottom of the first, and
     * its bottom half at the top of the second. */
    DISC_PIC_PC_TOP,
    DISC_PIC_PC_BOTTOM,
} disc_pic_kind_t;

typedef enum {
    DISC_PIC_IDLE = 0,
    DISC_PIC_READING,
    DISC_PIC_WRITING,
    DISC_PIC_LIGHTS,
} disc_pic_light_t;

typedef enum {
    DISC_PIC_BACK = 0, /* the screen behind it */
    DISC_PIC_EDGE,     /* the sleeve's outline, and an empty drive's */
    DISC_PIC_SLEEVE,
    DISC_PIC_DISC,
    DISC_PIC_SHEEN, /* two lighter wedges, which show the disc turning */
    DISC_PIC_HUB,
    DISC_PIC_HOLE, /* the hub's hole, its mark, and the index hole */
    DISC_PIC_SLOT, /* the head slot */
    DISC_PIC_HEAD,
    DISC_PIC_TAB,    /* the write-protect tab over the notch */
    DISC_PIC_SCREEN, /* the PC's */
    DISC_PIC_COLOURS,
} disc_pic_colour_t;

typedef struct {
    disc_pic_kind_t kind;
    disc_pic_light_t light; /* a disc's or the PC's (both halves the same) */
    bool is_protected;      /* the rest is a disc's only. Write-protected */
    uint8_t angle;          /* 0 to DISC_PIC_ANGLES - 1 */
    uint8_t head;           /* 0 to DISC_PIC_HEAD_MAX */
} disc_pic_t;

/* Whether two pictures look the same, so the platform draws only what has changed. */
bool disc_pic_same(const disc_pic_t *a, const disc_pic_t *b);

/* Row y (0 to DISC_PIC_SIZE - 1) of the picture, as disc_pic_colour_t numbers. */
void disc_pic_row(const disc_pic_t *p, unsigned y, uint8_t out[DISC_PIC_SIZE]);

#endif
