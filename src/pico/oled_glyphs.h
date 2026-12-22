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
 * The OLED's text: its fonts and the menu's own characters (oled.h). A header of its own, with nothing of the Pico's in
 * it, so that tools/screens draws the documents' pictures of the display from the same dots.
 */
#ifndef RMFE_PICO_OLED_GLYPHS_H
#define RMFE_PICO_OLED_GLYPHS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pico/font_4x6.h"
#include "pico/font_5x8.h"
#include "pico/font_7x13b.h"
#include "pico/oled.h"

typedef struct {
    unsigned w, h;
    const uint8_t *rows8; /* (ch - 0x20) * h + row: a byte a row, the leftmost pixel in bit 7 */
} oled_glyphs_t;

static const oled_glyphs_t oled_fonts[] = {
    [OLED_FONT_7X13B] = {FONT_7X13B_WIDTH, FONT_7X13B_HEIGHT, &font_7x13b_glyphs[0][0]},
    [OLED_FONT_5X8] = {FONT_5X8_WIDTH, FONT_5X8_HEIGHT, &font_5x8_glyphs[0][0]},
    [OLED_FONT_4X6] = {FONT_4X6_WIDTH, FONT_4X6_HEIGHT, &font_4x6_glyphs[0][0]},
};

/* The drive lights' dots, 7 x 7, a byte a row, the leftmost pixel in bit 6. */
#define OLED_DOT_SIZE 7u
static const uint8_t oled_dot_filled[OLED_DOT_SIZE] = {0x1C, 0x3E, 0x7F, 0x7F, 0x7F, 0x3E, 0x1C};
static const uint8_t oled_dot_hollow[OLED_DOT_SIZE] = {0x1C, 0x22, 0x41, 0x41, 0x41, 0x22, 0x1C};

/* The padlock, 6 x 9 so it stands clear of the next character in the 7 x 13 font: bit 5 is the leftmost pixel. Only
 * the rows' font shows it (core/ui.c). */
#define OLED_PADLOCK_COLS 6u
#define OLED_PADLOCK_ROWS 9u
static const uint8_t oled_padlock_rows[OLED_PADLOCK_ROWS] = {0x1E, 0x33, 0x33, 0x33, 0x3F, 0x3F, 0x33, 0x33, 0x3F};

#define OLED_TRIANGLE_ROWS 4u /* the scroll markers' height: 7 pixels wide at their base */

/* Whether a character's pixel (c, r) of its cell is lit. */
static inline bool oled_ink(const oled_glyphs_t *f, char ch, unsigned c, unsigned r) {
    if (ch == OLED_DOT_FILLED || ch == OLED_DOT_HOLLOW) {
        /* a 7 x 7 dot in the middle of the cell, or as much of it as the cell holds */
        unsigned top = f->h > OLED_DOT_SIZE ? (f->h - OLED_DOT_SIZE) / 2u : 0u;
        if (r < top || r - top >= OLED_DOT_SIZE || c >= OLED_DOT_SIZE) return false;
        const uint8_t *dot = ch == OLED_DOT_FILLED ? oled_dot_filled : oled_dot_hollow;
        return (dot[r - top] & (0x40u >> c)) != 0;
    }
    if (ch == OLED_ELLIPSIS) { /* dots a column apart on the baseline (the bold font's two rows thick) */
        unsigned base = f->h >= 13u ? f->h - 3u : f->h - 2u; /* the row "A" stands on */
        return c % 2u == (f->w > 5u ? 1u : 0u) && (r == base || (f->h >= 13u && r == base - 1u));
    }
    if (ch == OLED_MORE_UP || ch == OLED_MORE_DOWN) { /* 7 wide and 4 high, in the middle of the cell */
        unsigned top = f->h > OLED_TRIANGLE_ROWS ? (f->h - OLED_TRIANGLE_ROWS) / 2u : 0u;
        if (r < top || r - top >= OLED_TRIANGLE_ROWS || c >= 2u * OLED_TRIANGLE_ROWS - 1u) return false;
        unsigned half = ch == OLED_MORE_UP ? r - top : OLED_TRIANGLE_ROWS - 1u - (r - top); /* columns each side */
        unsigned mid = OLED_TRIANGLE_ROWS - 1u;
        return (c > mid ? c - mid : mid - c) <= half;
    }
    if (ch == OLED_PADLOCK) { /* standing on the row "A" does */
        unsigned top = f->h > OLED_PADLOCK_ROWS + 2u ? f->h - OLED_PADLOCK_ROWS - 2u : 0u;
        if (r < top || r - top >= OLED_PADLOCK_ROWS || c >= OLED_PADLOCK_COLS) return false;
        return (oled_padlock_rows[r - top] & (0x20u >> c)) != 0;
    }
    unsigned code = (unsigned char)ch;
    if (code < 0x20u || code > 0x7Eu) code = '?';
    return (f->rows8[(size_t)(code - 0x20u) * f->h + r] & (0x80u >> c)) != 0;
}

#endif
