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
 * The TFT's text: the 8 x 13 font and the menu's own characters (tft.h). A header of its own, with nothing of the
 * Pico's in it, so that tools/screens draws the documents' pictures of the display from the same dots.
 */
#ifndef RMFE_PICO_TFT_GLYPHS_H
#define RMFE_PICO_TFT_GLYPHS_H

#include <stdint.h>

#include "pico/font_8x13.h"
#include "pico/tft.h"

#define TFT_FONT_TOP_PAD 2u

/* TFT_ELLIPSIS, which the font hasn't got: three dots on the row "A" stands on. */
#define TFT_ELLIPSIS_ROW  10u
#define TFT_ELLIPSIS_BITS 0x92u

/* TFT_MORE_UP and TFT_MORE_DOWN, which it hasn't got either: a triangle 7 pixels wide and 4 high, in the middle of
 * the capitals' height. */
#define TFT_TRIANGLE_TOP  4u
#define TFT_TRIANGLE_ROWS 4u
static const uint8_t tft_triangle_up[TFT_TRIANGLE_ROWS] = {0x10, 0x38, 0x7C, 0xFE};

/* The glyph's row gr of one of the triangles. */
static inline uint8_t tft_triangle_row(char ch, unsigned gr) {
    if (gr < TFT_TRIANGLE_TOP || gr - TFT_TRIANGLE_TOP >= TFT_TRIANGLE_ROWS) return 0;
    unsigned k = gr - TFT_TRIANGLE_TOP;
    return tft_triangle_up[ch == TFT_MORE_UP ? k : TFT_TRIANGLE_ROWS - 1u - k];
}

/* TFT_PADLOCK: 7 pixels wide, as tall as a capital, standing on the same row. */
#define TFT_PADLOCK_TOP  2u
#define TFT_PADLOCK_ROWS 9u
static const uint8_t tft_padlock_rows[TFT_PADLOCK_ROWS] = {0x38, 0x44, 0x44, 0x44, 0xFE, 0xFE, 0xEE, 0xEE, 0xFE};

/* Row r (0 to TFT_ROW_H - 1) of a character's cell: a bit a pixel, the leftmost in bit 7. */
static inline uint8_t tft_glyph_row(char ch, unsigned r) {
    unsigned gr = r - TFT_FONT_TOP_PAD; /* wraps for the padding rows: tested below */
    if (gr < FONT_8X13_HEIGHT && ch >= FONT_8X13_FIRST && ch <= FONT_8X13_LAST)
        return font_8x13_glyphs[ch - FONT_8X13_FIRST][gr];
    if (ch == TFT_ELLIPSIS && gr == TFT_ELLIPSIS_ROW) return TFT_ELLIPSIS_BITS;
    if (ch == TFT_MORE_UP || ch == TFT_MORE_DOWN) return tft_triangle_row(ch, gr);
    if (ch == TFT_PADLOCK && gr >= TFT_PADLOCK_TOP && gr - TFT_PADLOCK_TOP < TFT_PADLOCK_ROWS)
        return tft_padlock_rows[gr - TFT_PADLOCK_TOP];
    return 0;
}

#endif
