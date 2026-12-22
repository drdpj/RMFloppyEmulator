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

/* The disc's picture: see disc_pic.h. Distances from the centre, which falls between two pixels, are in half pixels. */
#include "core/disc_pic.h"

#include "core/rmfe_assert.h"

#include <stdlib.h>

#define SLEEVE_FIRST 4u /* the sleeve is 56 pixels square, in the middle */
#define SLEEVE_LAST  59u
#define NOTCH_LEFT   55u
#define NOTCH_TOP    12u
#define NOTCH_BOTTOM 18u
#define EMPTY_LEFT   12u /* an empty drive's slot */
#define EMPTY_RIGHT  51u
#define EMPTY_TOP    30u
#define EMPTY_BOTTOM 33u
#define SLOT_TOP     42u
#define SLOT_BOTTOM  57u
#define PC_HALF      (DISC_PIC_SIZE / 2u)
#define HEAD_OUTER_Y 55u /* the middle of the head, over track 0 */
#define HALF(px)     (2 * (px))

enum {
    R_DISC = HALF(25),
    R_HUB = HALF(8),
    R_HUB_HOLE = HALF(5),
    R_INDEX = 3,         /* the index hole's radius, 1.5 pixels */
    INDEX_AT = HALF(12), /* and its distance from the centre */
    MARK_HALF_WIDTH = 3, /* the hub's mark */
    SLOT_HALF_WIDTH = 5, /* 6 pixels wide */
};

/* 256 times the sine of k * 15 degrees, for a quarter turn. */
static const int16_t quarter[DISC_PIC_ANGLES / 4u + 1u] = {0, 66, 128, 181, 222, 247, 256};

static int sine(unsigned k) {
    const unsigned q = DISC_PIC_ANGLES / 4u;
    k %= DISC_PIC_ANGLES;
    if (k <= q) return quarter[k];
    if (k <= 2u * q) return quarter[2u * q - k];
    if (k <= 3u * q) return -quarter[k - 2u * q];
    return -quarter[4u * q - k];
}

bool disc_pic_same(const disc_pic_t *a, const disc_pic_t *b) {
    RMFE_ASSERT(a && b);
    if (a->kind != b->kind) return false;
    switch (a->kind) {
        case DISC_PIC_EMPTY:
            return true;
        case DISC_PIC_PC_TOP:
        case DISC_PIC_PC_BOTTOM:
            return a->light == b->light;
        case DISC_PIC_WITH_DISC:
            break;
    }
    return a->light == b->light && a->is_protected == b->is_protected && a->angle == b->angle && a->head == b->head;
}

/* Inside the disc's edge, at (dx, dy) from the centre, r2 the distance squared. c and s: the angle's cosine and sine.
 */
static disc_pic_colour_t disc_colour(const disc_pic_t *p, unsigned y, int dx, int dy, int r2, int c, int s) {
    if (y >= SLOT_TOP && y <= SLOT_BOTTOM && abs(dx) <= SLOT_HALF_WIDTH) { /* the sleeve's: it doesn't turn */
        unsigned head = HEAD_OUTER_Y - p->head;
        return y + 1u >= head && y <= head + 1u ? DISC_PIC_HEAD : DISC_PIC_SLOT;
    }
    /* the point in the disc's own frame: along, and across, the line its marks are on */
    int along = (dx * c + dy * s) / 256, across = (dy * c - dx * s) / 256;
    if (r2 < R_HUB_HOLE * R_HUB_HOLE) return DISC_PIC_HOLE;
    if (r2 < R_HUB * R_HUB) return along > 0 && abs(across) <= MARK_HALF_WIDTH ? DISC_PIC_HOLE : DISC_PIC_HUB;
    int from_index = along - INDEX_AT;
    if (from_index * from_index + across * across <= R_INDEX * R_INDEX) return DISC_PIC_HOLE;
    return 4 * abs(across) < abs(along) ? DISC_PIC_SHEEN : DISC_PIC_DISC;
}

/* The PC: a monitor on its stand, and the case under it with a drive's slot. */
static disc_pic_colour_t pc_colour(unsigned x, unsigned y) {
    static const struct {
        uint8_t left, top, right, bottom, colour;
    } box[] = {
        /* the first that holds the pixel */
        {15, 11, 48, 32, DISC_PIC_SCREEN}, {11, 7, 52, 36, DISC_PIC_HUB},     {27, 37, 36, 40, DISC_PIC_HUB},
        {36, 47, 54, 48, DISC_PIC_SLOT},   {10, 47, 12, 49, DISC_PIC_SCREEN}, {6, 41, 57, 55, DISC_PIC_HUB},
    };
    for (unsigned k = 0; k < sizeof box / sizeof box[0]; k++) {
        if (x >= box[k].left && x <= box[k].right && y >= box[k].top && y <= box[k].bottom)
            return (disc_pic_colour_t)box[k].colour;
    }
    return DISC_PIC_BACK;
}

static disc_pic_colour_t empty_colour(unsigned x, unsigned y) {
    bool slot = x >= EMPTY_LEFT && x <= EMPTY_RIGHT && y >= EMPTY_TOP && y <= EMPTY_BOTTOM;
    return slot ? DISC_PIC_EDGE : DISC_PIC_BACK;
}

void disc_pic_row(const disc_pic_t *p, unsigned y, uint8_t out[DISC_PIC_SIZE]) {
    RMFE_ASSERT(p && out && y < DISC_PIC_SIZE && p->angle < DISC_PIC_ANGLES && p->head <= DISC_PIC_HEAD_MAX);
    const bool disc = p->kind == DISC_PIC_WITH_DISC;
    const int c = sine(p->angle + DISC_PIC_ANGLES / 4u), s = sine(p->angle);
    const int dy = 2 * (int)y - ((int)DISC_PIC_SIZE - 1);
    for (unsigned x = 0; x < DISC_PIC_SIZE; x++) {
        disc_pic_colour_t colour;
        const int dx = 2 * (int)x - ((int)DISC_PIC_SIZE - 1), r2 = dx * dx + dy * dy;
        if (p->kind == DISC_PIC_PC_TOP) {
            colour = y >= PC_HALF ? pc_colour(x, y - PC_HALF) : DISC_PIC_BACK;
        } else if (p->kind == DISC_PIC_PC_BOTTOM) {
            colour = y < PC_HALF ? pc_colour(x, y + PC_HALF) : DISC_PIC_BACK;
        } else if (x < SLEEVE_FIRST || x > SLEEVE_LAST || y < SLEEVE_FIRST || y > SLEEVE_LAST) {
            colour = DISC_PIC_BACK;
        } else if (disc && x >= NOTCH_LEFT && y >= NOTCH_TOP && y <= NOTCH_BOTTOM) {
            colour = p->is_protected ? DISC_PIC_TAB : DISC_PIC_BACK;
        } else if (x == SLEEVE_FIRST || x == SLEEVE_LAST || y == SLEEVE_FIRST || y == SLEEVE_LAST) {
            colour = DISC_PIC_EDGE;
        } else if (!disc) {
            colour = empty_colour(x, y);
        } else if (r2 < R_DISC * R_DISC) {
            colour = disc_colour(p, y, dx, dy, r2, c, s);
        } else {
            colour = DISC_PIC_SLEEVE;
        }
        out[x] = (uint8_t)colour;
    }
}
