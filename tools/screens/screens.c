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
 * Draws the displays' screens for the documents: runs the menu itself (core/ui.h) through a few actions, and writes
 * what the TFT would show, dot for dot, as DIR/<name>.ppm (320 x 240), and a 128 x 64 OLED as DIR/oled-<name>.ppm. The
 * images' names are made up. The title's version is left out, or every release would change every picture.
 * tools/screens/make_screens.py runs it and makes the PNGs.
 *
 * usage: screens DIR
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/disc_pic.h"
#include "core/rmfe_assert.h"
#include "core/ui.h"
#include "core/version.h"
#include "pico/oled.h"
#include "pico/oled_glyphs.h"
#include "pico/panel_colours.h"
#include "pico/tft.h"
#include "pico/tft_glyphs.h"

static ui_t ui;
static ui_unit_t unit;
static dirlist_t list;
static ui_activity_t act;
static uint32_t now;
static uint16_t screen[TFT_H][TFT_W];
static const char *dir;

static void die(const char *what) {
    fprintf(stderr, "screens: %s\n", what);
    exit(1);
}

_Noreturn void rmfe_assert_fail(const char *file, int line, const char *expr) {
    fprintf(stderr, "screens: %s:%d: %s\n", file, line, expr);
    abort();
}

/* As src/pico/panel.c's draw() and src/pico/tft.c's tft_text_row() do. */
static void draw(void) {
    memset(screen, 0, sizeof screen);
    const char version[] = "v" RMFE_VERSION;
    for (unsigned row = 0; row < UI_ROWS; row++) {
        char text[UI_COLS + 1];
        snprintf(text, sizeof text, "%s", ui.screen.text[row]);
        char *v = row == 0 ? strstr(text, version) : NULL;
        if (v) memset(v, ' ', strlen(version));
        unsigned a = ui.screen.attr[row], cols = ui_row_cols(&ui, row);
        for (unsigned y = 0; y < TFT_ROW_H; y++) {
            for (unsigned x = 0; x < cols * FONT_8X13_WIDTH; x++) {
                unsigned c = x / FONT_8X13_WIDTH;
                uint8_t g = tft_glyph_row(c < strlen(text) ? text[c] : ' ', y);
                screen[row * TFT_ROW_H + y][x] = (g & (0x80u >> x % FONT_8X13_WIDTH)) ? fg[a] : bg[a];
            }
        }
    }
    for (unsigned d = 0; d < IDC_PHYS_DRIVES; d++) {
        disc_pic_t p;
        if (!ui_disc(&ui, d, &p)) return;
        for (unsigned y = 0; y < DISC_PIC_SIZE; y++) {
            uint8_t row[DISC_PIC_SIZE];
            disc_pic_row(&p, y, row);
            for (unsigned x = 0; x < DISC_PIC_SIZE; x++)
                screen[(UI_DISC_FIRST_ROW + d * UI_DISC_ROWS) * TFT_ROW_H + y][TFT_W - DISC_PIC_SIZE + x] =
                    disc_colours[p.light][row[x]];
        }
    }
}

#define OLED_H 64u

/* A row of text on the OLED, as src/pico/oled.c's oled_text(). */
static void oled_row(unsigned y, oled_font_t font, const char *text, bool inverse) {
    const oled_glyphs_t *f = &oled_fonts[font];
    for (unsigned r = 0; r < f->h; r++) {
        for (unsigned x = 0; x < OLED_W; x++) {
            unsigned k = x / f->w;
            bool on = k < OLED_W / f->w && k < strlen(text) && oled_ink(f, text[k], x % f->w, r);
            screen[y + r][x] = on != inverse ? 0xFFFFu : 0;
        }
    }
}

/* As src/pico/panel.c's draw_oled() and oled_layout() do, for 128 x 64. */
static void draw_oled(void) {
    memset(screen, 0, sizeof screen);
    const unsigned rows = 4, status_y = OLED_H - oled_fonts[OLED_FONT_5X8].h;
    for (unsigned row = 0; row < rows; row++)
        oled_row(row * oled_fonts[OLED_FONT_7X13B].h, OLED_FONT_7X13B, ui.screen.text[row],
                 ui.screen.attr[row] == UI_ATTR_CURSOR);
    for (unsigned x = 0; x < OLED_W; x++)
        screen[status_y - 2u][x] = 0xFFFFu;
    oled_row(status_y, OLED_FONT_5X8, ui.screen.text[rows], ui.screen.attr[rows] == UI_ATTR_CURSOR);
}

static void shot(const char *name) {
    bool oled = ui.layout == UI_LAYOUT_OLED_64;
    unsigned w = oled ? OLED_W : TFT_W, h = oled ? OLED_H : TFT_H;
    if (oled) {
        draw_oled();
    } else {
        draw();
    }
    char path[512];
    snprintf(path, sizeof path, "%s/%s.ppm", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) die("can't write the picture");
    fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (unsigned y = 0; y < h; y++) {
        for (unsigned x = 0; x < w; x++) {
            unsigned p = screen[y][x], r = p >> 11, g = p >> 5 & 0x3Fu, b = p & 0x1Fu;
            fputc((int)(r << 3 | r >> 2), f);
            fputc((int)(g << 2 | g >> 4), f);
            fputc((int)(b << 3 | b >> 2), f);
        }
    }
    if (fclose(f)) die("can't write the picture");
}

static void event(rotary_event_t e) {
    now += 10;
    ui_event(&ui, e, now);
}

static void wait_ms(uint32_t ms) {
    for (uint32_t end = now + ms; now < end;) {
        now += 40;
        ui_tick(&ui, now);
    }
}

/* Turns the knob, one way and then the other, until the row under the cursor has `text` in it. */
static void turn_to(const char *text) {
    for (unsigned n = 0; n < 128; n++) {
        for (unsigned row = 0; row < UI_ROWS; row++) {
            if (ui.screen.attr[row] == UI_ATTR_CURSOR && strstr(ui.screen.text[row], text)) return;
        }
        event(n < 64 ? ROTARY_CW : ROTARY_CCW);
    }
    die(text);
}

static void put(unsigned d, const char *path, bool read_only) {
    ui_drive_t *dr = &unit.drive[d];
    *dr = (ui_drive_t){.present = true, .read_only = read_only, .kind = DISK_IMAGE_IMD, .cylinders = 40};
    strcpy(dr->path, path);
    ui_set_unit(&ui, &unit);
}

/* The menu's request for the folder, answered. */
static void answer_list(void) {
    static const struct {
        const char *name;
        bool is_dir, is_protected;
    } card[] = {{"GAMES", true, false},
                {"SCHOOL", true, false},
                {"SYSTEM.IMD", false, true},
                {"BASIC PROGRAMS.IMD", false, false},
                {"LETTERS.IMD", false, false},
                {"NETBALL SCORES.IMD", false, false},
                {"WORD PROCESSOR.IMD", false, true}};
    ui_request_t r;
    if (!ui_take_request(&ui, &r) || r.kind != UI_REQ_LIST) die("the menu didn't ask for the folder");
    dirlist_clear(&list);
    for (unsigned i = 0; i < sizeof card / sizeof card[0]; i++) {
        if (!dirlist_add(&list, card[i].name, card[i].is_dir, false)) die("the list is full");
        if (card[i].is_protected) dirlist_set_protected(&list, list.count - 1u, true);
    }
    ui_request_done(&ui, true, NULL, now);
}

static void start(void) {
    memset(&unit, 0, sizeof unit);
    memset(&act, 0, sizeof act);
    config_defaults(&unit.config);
    unit.card = unit.rom = true;
    now = 5000;
    dirlist_clear(&list);
    ui_init(&ui, &list, now);
    put(0, "SYSTEM.IMD", true);
    put(1, "LETTERS.IMD", false);
    ui_set_activity(&ui, &act, now);
}

/* Drive d used, for long enough for its picture's head to get to the track. */
static void use_drive(unsigned d, bool writing, uint8_t track) {
    act.drive_writing[d] = writing;
    act.drive_has_track[d] = true;
    act.drive_track[d] = track;
    for (unsigned n = 0; n < 20; n++) {
        act.commands++;
        act.drive_commands[d]++;
        ui_set_activity(&ui, &act, now);
        wait_ms(40);
    }
}

static void open_list(ui_layout_t layout) {
    start();
    ui_set_layout(&ui, layout);
    event(ROTARY_CW); /* shows the cursor, on A */
    event(ROTARY_CW);
    event(ROTARY_PRESS);
    answer_list();
}

int main(int argc, char **argv) {
    if (argc != 2) die("usage: screens DIR");
    dir = argv[1];

    start();
    use_drive(0, false, 12);
    shot("home-reading");

    start();
    use_drive(1, true, 27);
    shot("home-writing");

    open_list(UI_LAYOUT_TFT);
    turn_to("BASIC PROGRAMS");
    shot("choose");

    open_list(UI_LAYOUT_TFT);
    turn_to("BASIC PROGRAMS");
    event(ROTARY_LONG_PRESS);
    shot("protect");

    open_list(UI_LAYOUT_TFT);
    turn_to("(new disc)");
    event(ROTARY_PRESS);
    shot("new-disc");

    start();
    event(ROTARY_CW);
    event(ROTARY_LONG_PRESS);
    turn_to("USB storage");
    event(ROTARY_PRESS);
    turn_to("yes");
    shot("usb-setting");

    start();
    memset(unit.drive, 0, sizeof unit.drive);
    unit.card = false;
    unit.usb = true;
    ui_set_unit(&ui, &unit);
    ui_set_activity(&ui, &act, now);
    act.usb_reads++;
    ui_set_activity(&ui, &act, now);
    wait_ms(40);
    shot("usb-on-pc");

    start();
    ui_set_layout(&ui, UI_LAYOUT_OLED_64);
    use_drive(0, false, 12);
    shot("oled-home");

    open_list(UI_LAYOUT_OLED_64);
    turn_to("NETBALL");
    shot("oled-choose");
    return 0;
}
