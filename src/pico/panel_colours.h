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
 * The TFT's colours for the menu's rows (core/ui.h) and the discs' pictures (core/disc_pic.h). A header of its own,
 * with nothing of the Pico's in it, so that tools/screens draws the documents' pictures of the display in the same
 * ones.
 */
#ifndef RMFE_PICO_PANEL_COLOURS_H
#define RMFE_PICO_PANEL_COLOURS_H

#include <stdint.h>

#include "core/disc_pic.h"
#include "core/ui.h"
#include "pico/tft.h"

/* A row's text and the colour behind it, by ui_attr_t. */
static const uint16_t fg[] = {
    [UI_ATTR_NORMAL] = TFT_RGB565(230, 230, 230), [UI_ATTR_TITLE] = TFT_RGB565(0, 0, 0),
    [UI_ATTR_CURSOR] = TFT_RGB565(0, 0, 0),       [UI_ATTR_FAINT] = TFT_RGB565(140, 140, 140),
    [UI_ATTR_WARN] = TFT_RGB565(255, 100, 60),    [UI_ATTR_READ] = TFT_RGB565(60, 230, 60),
    [UI_ATTR_WRITE] = TFT_RGB565(255, 150, 0),
};
static const uint16_t bg[] = {
    [UI_ATTR_NORMAL] = 0,
    [UI_ATTR_TITLE] = TFT_RGB565(255, 176, 0),
    [UI_ATTR_CURSOR] = TFT_RGB565(0, 190, 255),
    [UI_ATTR_FAINT] = 0,
    [UI_ATTR_WARN] = 0,
    [UI_ATTR_READ] = 0,
    [UI_ATTR_WRITE] = 0,
};

/* The discs' pictures' colours (core/disc_pic.h), by the light: green reading, orange writing, as the rows'. */
static const uint16_t disc_colours[DISC_PIC_LIGHTS][DISC_PIC_COLOURS] = {
    [DISC_PIC_IDLE] = {[DISC_PIC_BACK] = 0,
                       [DISC_PIC_EDGE] = TFT_RGB565(95, 95, 105),
                       [DISC_PIC_SLEEVE] = TFT_RGB565(45, 45, 52),
                       [DISC_PIC_DISC] = TFT_RGB565(92, 62, 44),
                       [DISC_PIC_SHEEN] = TFT_RGB565(128, 92, 68),
                       [DISC_PIC_HUB] = TFT_RGB565(175, 175, 180),
                       [DISC_PIC_HOLE] = 0,
                       [DISC_PIC_SLOT] = TFT_RGB565(20, 20, 24),
                       [DISC_PIC_HEAD] = TFT_RGB565(200, 200, 200),
                       [DISC_PIC_TAB] = TFT_RGB565(205, 205, 212),
                       [DISC_PIC_SCREEN] = TFT_RGB565(20, 50, 90)},
    [DISC_PIC_READING] = {[DISC_PIC_BACK] = 0,
                          [DISC_PIC_EDGE] = TFT_RGB565(60, 170, 60),
                          [DISC_PIC_SLEEVE] = TFT_RGB565(45, 45, 52),
                          [DISC_PIC_DISC] = TFT_RGB565(58, 92, 50),
                          [DISC_PIC_SHEEN] = TFT_RGB565(86, 140, 74),
                          [DISC_PIC_HUB] = TFT_RGB565(175, 175, 180),
                          [DISC_PIC_HOLE] = 0,
                          [DISC_PIC_SLOT] = TFT_RGB565(20, 20, 24),
                          [DISC_PIC_HEAD] = TFT_RGB565(60, 230, 60),
                          [DISC_PIC_TAB] = TFT_RGB565(205, 205, 212),
                          [DISC_PIC_SCREEN] = TFT_RGB565(60, 230, 60)},
    [DISC_PIC_WRITING] = {[DISC_PIC_BACK] = 0,
                          [DISC_PIC_EDGE] = TFT_RGB565(190, 120, 20),
                          [DISC_PIC_SLEEVE] = TFT_RGB565(45, 45, 52),
                          [DISC_PIC_DISC] = TFT_RGB565(120, 74, 26),
                          [DISC_PIC_SHEEN] = TFT_RGB565(170, 110, 46),
                          [DISC_PIC_HUB] = TFT_RGB565(175, 175, 180),
                          [DISC_PIC_HOLE] = 0,
                          [DISC_PIC_SLOT] = TFT_RGB565(20, 20, 24),
                          [DISC_PIC_HEAD] = TFT_RGB565(255, 150, 0),
                          [DISC_PIC_TAB] = TFT_RGB565(205, 205, 212),
                          [DISC_PIC_SCREEN] = TFT_RGB565(255, 150, 0)},
};

#endif
