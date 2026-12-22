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
#include "core/disk_blank.h"
#include "core/ui.h"
#include "core/version.h"

#include <stdio.h>
#include <string.h>

#include "unity.h"

/* Expected rows written out by hand from the layout in core/ui.c and docs/sd-card.md, "Choosing an image". */

static dirlist_t list;
static ui_t u;
static ui_unit_t unit;
static uint32_t now;
static ui_request_t req;

static void drive(unsigned d, const char *path, disk_image_kind_t kind, unsigned cyls, bool ro) {
    ui_drive_t *dr = &unit.drive[d];
    memset(dr, 0, sizeof *dr);
    if (!path) return;
    dr->present = true;
    dr->kind = kind;
    dr->cylinders = cyls;
    dr->read_only = ro;
    strcpy(dr->path, path);
}

void setUp(void) {
    memset(&unit, 0, sizeof unit);
    config_defaults(&unit.config);
    unit.config.show_discs = false; /* the discs' pictures have tests of their own, at the end */
    unit.card = true;
    unit.rom = true;
    now = 5000;
    dirlist_clear(&list);
    ui_init(&u, &list, now);
    ui_set_unit(&u, &unit);
}
void tearDown(void) {}

static void row_is(unsigned row, ui_attr_t attr, const char *want) {
    char padded[UI_COLS + 1];
    memset(padded, ' ', UI_COLS);
    padded[UI_COLS] = '\0';
    memcpy(padded, want, strlen(want));
    TEST_ASSERT_EQUAL_STRING_MESSAGE(padded, u.screen.text[row], "row text");
    TEST_ASSERT_EQUAL_MESSAGE(attr, u.screen.attr[row], "row attribute");
}

/* A list row with a scroll marker as its cols-th column: text padded to the column before, then mark
 * (UI_MORE_UP, UI_MORE_DOWN or a space). The TFT's is in from the edge, its next-to-last column; an OLED's is its
 * last. */
static void row_marked(unsigned row, ui_attr_t attr, const char *text, char mark, unsigned cols) {
    TEST_ASSERT_TRUE_MESSAGE(cols <= UI_COLS && strlen(text) < cols, "the text leaves the marker's column");
    char want[UI_COLS * 2 + 2]; /* room for any text: the assert above keeps it to UI_COLS */
    snprintf(want, sizeof want, "%-*s%c", (int)(cols - 1u), text, mark);
    row_is(row, attr, want);
}

static void tft_row(unsigned row, ui_attr_t attr, const char *text, char mark) {
    row_marked(row, attr, text, mark, UI_COLS - 1u);
}

static void oled_row(unsigned row, ui_attr_t attr, const char *text, char mark) {
    row_marked(row, attr, text, mark, UI_OLED_COLS);
}

/* The TFT's title row: `title` at the left, the version at the right with a space after it (core/ui.c). */
static void title_is(const char *title) {
    const char version[] = "v" RMFE_VERSION " ";
    char want[UI_COLS + 1];
    memset(want, ' ', UI_COLS);
    want[UI_COLS] = '\0';
    memcpy(want, title, strlen(title));
    memcpy(want + UI_COLS - strlen(version), version, strlen(version));
    row_is(0, UI_ATTR_TITLE, want);
}

static void event(rotary_event_t e) {
    now += 10;
    ui_event(&u, e, now);
}

/* Home hides its cursor until the knob is used, and the first turn only shows it (core/ui.h): the knob used once,
 * as most tests start. */
static void show_cursor(void) {
    event(ROTARY_CCW);
}

static void tick(uint32_t ms) {
    now += ms;
    ui_tick(&u, now);
}

static void take(ui_request_kind_t kind, unsigned d, const char *path) {
    TEST_ASSERT_TRUE(ui_take_request(&u, &req));
    TEST_ASSERT_EQUAL(kind, req.kind);
    TEST_ASSERT_EQUAL_UINT(d, req.drive);
    TEST_ASSERT_EQUAL_STRING(path, req.path);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req)); /* one at a time */
}

/* The platform lists a folder: entries as the card gives them (unsorted), names ending in / are folders. */
static void list_done(const char *const *names, unsigned n) {
    dirlist_clear(&list);
    for (unsigned i = 0; i < n; i++) {
        size_t len = strlen(names[i]);
        char name[64];
        strcpy(name, names[i]);
        bool dir = name[len - 1] == '/';
        if (dir) name[len - 1] = '\0';
        TEST_ASSERT_TRUE(dirlist_add(&list, name, dir, false));
    }
    ui_request_done(&u, true, NULL, now);
}

/* --- home ------------------------------------------------------------------------------------------------ */

static void test_home_shows_each_drive_with_its_kind_and_no_cursor_until_the_knob_is_used(void) {
    drive(0, "games/Dragon World.IMD", DISK_IMAGE_IMD, 40, false);
    drive(1, "work.hfe", DISK_IMAGE_HFE, 80, true);
    ui_set_unit(&u, &unit);
    title_is(" RMFloppyEmulator");
    row_is(2, UI_ATTR_NORMAL, "A: Dragon World.IMD");
    row_is(3, UI_ATTR_NORMAL, "");
    row_is(4, UI_ATTR_FAINT, "   IMD, 40 cylinders");
    row_is(6, UI_ATTR_NORMAL, "B: work.hfe");
    row_is(8, UI_ATTR_FAINT, "   HFE, 80 cylinders, write-protected");
    row_is(11, UI_ATTR_NORMAL, "");
    row_is(13, UI_ATTR_NORMAL, "");
    row_is(14, UI_ATTR_FAINT, " Turn, press: choose. Hold: settings");
    show_cursor();
    row_is(2, UI_ATTR_CURSOR, "A: Dragon World.IMD");
    row_is(3, UI_ATTR_CURSOR, "");
    row_is(6, UI_ATTR_NORMAL, "B: work.hfe");
}

static void test_home_shows_a_raw_image_as_img(void) {
    drive(0, "BASIC-disk1.img", DISK_IMAGE_IMG, 80, false);
    ui_set_unit(&u, &unit);
    row_is(2, UI_ATTR_NORMAL, "A: BASIC-disk1.img");
    row_is(4, UI_ATTR_FAINT, "   IMG, 80 cylinders");
}

static void test_the_first_turn_only_shows_the_cursor_and_it_hides_again_without_the_knob(void) {
    event(ROTARY_CW);
    row_is(2, UI_ATTR_CURSOR, "A: (empty)"); /* not moved */
    event(ROTARY_CW);
    row_is(6, UI_ATTR_CURSOR, "B: (empty)");
    tick(UI_CURSOR_MS - 1);
    row_is(6, UI_ATTR_CURSOR, "B: (empty)");
    tick(1);
    row_is(6, UI_ATTR_NORMAL, "B: (empty)");
    event(ROTARY_CW); /* back on B, where it was */
    row_is(2, UI_ATTR_NORMAL, "A: (empty)");
    row_is(6, UI_ATTR_CURSOR, "B: (empty)");
}

static void test_the_first_press_only_shows_the_cursor(void) {
    event(ROTARY_PRESS);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    row_is(2, UI_ATTR_CURSOR, "A: (empty)");
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
}

static void test_an_empty_drive_says_so(void) {
    row_is(2, UI_ATTR_NORMAL, "A: (empty)");
    row_is(4, UI_ATTR_FAINT, "");
    row_is(6, UI_ATTR_NORMAL, "B: (empty)");
}

static void test_a_long_name_runs_onto_the_next_row_and_ends_in_an_ellipsis_if_still_too_long(void) {
    /* 37 columns a row after "A: ": 80 characters show 37 + 36, then the ellipsis */
    char path[81];
    for (unsigned i = 0; i < 80; i++)
        path[i] = (char)('a' + i % 26u);
    path[80] = '\0';
    drive(0, path, DISK_IMAGE_IMD, 40, false);
    ui_set_unit(&u, &unit);
    char want2[41] = "A: ", want3[41] = "   ";
    memcpy(want2 + 3, path, 37);
    want2[40] = '\0';
    memcpy(want3 + 3, path + 37, 36);
    want3[39] = UI_ELLIPSIS;
    want3[40] = '\0';
    row_is(2, UI_ATTR_NORMAL, want2);
    row_is(3, UI_ATTR_NORMAL, want3);
}

static void test_no_card_or_no_rom_is_a_warning(void) {
    unit.card = false;
    ui_set_unit(&u, &unit);
    row_is(11, UI_ATTR_WARN, " No SD card");
    unit.card = true;
    unit.rom = false;
    ui_set_unit(&u, &unit);
    row_is(11, UI_ATTR_WARN, " No IDC ROM: the 480Z can't boot");
}

static void test_turning_at_home_picks_a_drive_and_stops_at_the_ends(void) {
    show_cursor();
    event(ROTARY_CW);
    row_is(2, UI_ATTR_NORMAL, "A: (empty)");
    row_is(6, UI_ATTR_CURSOR, "B: (empty)");
    event(ROTARY_CW);
    row_is(6, UI_ATTR_CURSOR, "B: (empty)");
    event(ROTARY_CCW);
    event(ROTARY_CCW);
    row_is(2, UI_ATTR_CURSOR, "A: (empty)");
}

static void test_only_rows_that_change_are_dirty(void) {
    show_cursor();
    TEST_ASSERT_EQUAL_HEX32((1u << UI_ROWS) - 1u, u.screen.dirty); /* at first, everything */
    ui_drawn(&u);
    tick(100);
    TEST_ASSERT_EQUAL_HEX32(0, u.screen.dirty);
    event(ROTARY_CW);
    TEST_ASSERT_EQUAL_HEX32((1u << 2) | (1u << 3) | (1u << 6) | (1u << 7), u.screen.dirty);
}

/* --- choosing ---------------------------------------------------------------------------------------------- */

static void test_press_lists_the_folder_of_the_drives_image(void) {
    show_cursor();
    drive(0, "games/x.imd", DISK_IMAGE_IMD, 40, false);
    ui_set_unit(&u, &unit);
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "games");
    row_is(0, UI_ATTR_TITLE, " Drive A: choose an image");
    row_is(1, UI_ATTR_FAINT, " /games");
    row_is(2, UI_ATTR_CURSOR, "  (eject)");
    row_is(3, UI_ATTR_NORMAL, "  (new disc)");
    row_is(4, UI_ATTR_NORMAL, "  ../");
    row_is(5, UI_ATTR_FAINT, "  Reading the card...");
    row_is(14, UI_ATTR_FAINT, " Press: choose. Hold: back");
}

static void test_the_list_comes_sorted_with_the_cursor_on_the_drives_image(void) {
    show_cursor();
    drive(0, "games/x.imd", DISK_IMAGE_IMD, 40, false);
    ui_set_unit(&u, &unit);
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "games");
    const char *names[] = {"zz.imd", "x.imd", "sub/"};
    list_done(names, 3);
    row_is(2, UI_ATTR_NORMAL, "  (eject)");
    row_is(3, UI_ATTR_NORMAL, "  (new disc)");
    row_is(4, UI_ATTR_NORMAL, "  ../");
    row_is(5, UI_ATTR_NORMAL, "  sub/");
    row_is(6, UI_ATTR_CURSOR, "* x.imd");
    row_is(7, UI_ATTR_NORMAL, "  zz.imd");
    row_is(8, UI_ATTR_NORMAL, "");
}

static void test_an_empty_drive_lists_the_root_without_eject_or_up(void) {
    show_cursor();
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    row_is(1, UI_ATTR_FAINT, " /");
    const char *names[] = {"b.hfe", "a.imd"};
    list_done(names, 2);
    row_is(2, UI_ATTR_NORMAL, "  (new disc)"); /* the cursor starts past it (core/ui.c, listed) */
    row_is(3, UI_ATTR_CURSOR, "  a.imd");
    row_is(4, UI_ATTR_NORMAL, "  b.hfe");
}

static void test_a_folder_with_no_images_says_so(void) {
    show_cursor();
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    list_done(NULL, 0);
    row_is(2, UI_ATTR_CURSOR, "  (new disc)"); /* the only row: the cursor stays on it */
    row_is(3, UI_ATTR_FAINT, "  (no images here)");
}

static void test_choosing_an_image_asks_for_it_and_goes_home_to_wait(void) {
    show_cursor();
    event(ROTARY_CW);
    event(ROTARY_PRESS); /* drive B */
    take(UI_REQ_LIST, 1, "");
    const char *names[] = {"a.imd"};
    list_done(names, 1);
    event(ROTARY_PRESS);
    take(UI_REQ_INSERT, 1, "a.imd");
    title_is(" RMFloppyEmulator");
    row_is(13, UI_ATTR_NORMAL, " B: inserting...");
    row_is(14, UI_ATTR_FAINT, " Working...");
    tick(UI_MESSAGE_MS * 2); /* the message stays while the request is out */
    row_is(13, UI_ATTR_NORMAL, " B: inserting...");
    drive(1, "a.imd", DISK_IMAGE_IMD, 40, false);
    ui_set_unit(&u, &unit);
    ui_request_done(&u, true, NULL, now);
    row_is(6, UI_ATTR_CURSOR, "B: a.imd");
    row_is(13, UI_ATTR_NORMAL, " B: a.imd");
    row_is(14, UI_ATTR_FAINT, " Turn, press: choose. Hold: settings");
    tick(UI_MESSAGE_MS - 1);
    row_is(13, UI_ATTR_NORMAL, " B: a.imd");
    tick(1);
    row_is(13, UI_ATTR_NORMAL, "");
}

static void test_a_failed_insert_says_why(void) {
    show_cursor();
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    const char *names[] = {"bad.imd"};
    list_done(names, 1);
    event(ROTARY_PRESS);
    take(UI_REQ_INSERT, 0, "bad.imd");
    ui_request_done(&u, false, "not an IMD image", now);
    row_is(13, UI_ATTR_WARN, " A: not an IMD image");
}

static void test_the_image_in_the_other_drive_is_marked_and_refused(void) {
    show_cursor();
    drive(0, "a.imd", DISK_IMAGE_IMD, 40, false);
    ui_set_unit(&u, &unit);
    event(ROTARY_CW);
    event(ROTARY_PRESS); /* drive B */
    take(UI_REQ_LIST, 1, "");
    const char *names[] = {"a.imd", "b.imd"};
    list_done(names, 2);
    row_is(3, UI_ATTR_CURSOR, "A a.imd");
    event(ROTARY_PRESS);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    row_is(0, UI_ATTR_TITLE, " Drive B: choose an image");
    row_is(13, UI_ATTR_WARN, " That image is in drive A");
}

static void test_choosing_the_image_already_in_the_drive_just_goes_home(void) {
    show_cursor();
    drive(0, "a.imd", DISK_IMAGE_IMD, 40, false);
    ui_set_unit(&u, &unit);
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    const char *names[] = {"a.imd"};
    list_done(names, 1);
    row_is(4, UI_ATTR_CURSOR, "* a.imd");
    event(ROTARY_PRESS);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    title_is(" RMFloppyEmulator");
}

static void test_into_a_folder_and_back_up_lands_on_that_folder(void) {
    show_cursor();
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    const char *root[] = {"a.imd", "games/", "demos/"};
    list_done(root, 3);
    event(ROTARY_CW); /* (new disc), demos/, games/, a.imd: from demos/ to games/ */
    row_is(4, UI_ATTR_CURSOR, "  games/");
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "games");
    const char *games[] = {"x.imd"};
    list_done(games, 1);
    row_is(1, UI_ATTR_FAINT, " /games");
    row_is(2, UI_ATTR_NORMAL, "  (new disc)");
    row_is(3, UI_ATTR_CURSOR, "  ../");
    row_is(4, UI_ATTR_NORMAL, "  x.imd");
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    list_done(root, 3);
    row_is(4, UI_ATTR_CURSOR, "  games/");
}

static void test_an_image_in_a_folder_is_asked_for_by_its_whole_path(void) {
    show_cursor();
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    const char *root[] = {"games/"};
    list_done(root, 1);
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "games");
    const char *games[] = {"x.imd"};
    list_done(games, 1);
    event(ROTARY_CW);
    event(ROTARY_PRESS);
    take(UI_REQ_INSERT, 0, "games/x.imd");
}

static void test_eject_asks_to_empty_the_drive(void) {
    show_cursor();
    drive(0, "a.imd", DISK_IMAGE_IMD, 40, false);
    ui_set_unit(&u, &unit);
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    const char *names[] = {"a.imd"};
    list_done(names, 1);
    event(ROTARY_CCW);
    event(ROTARY_CCW); /* from a.imd past (new disc) up to (eject) */
    row_is(2, UI_ATTR_CURSOR, "  (eject)");
    event(ROTARY_PRESS);
    take(UI_REQ_EJECT, 0, "");
    row_is(13, UI_ATTR_NORMAL, " A: emptying...");
    drive(0, NULL, DISK_IMAGE_IMD, 0, false);
    ui_set_unit(&u, &unit);
    ui_request_done(&u, true, NULL, now);
    row_is(2, UI_ATTR_CURSOR, "A: (empty)");
    row_is(13, UI_ATTR_NORMAL, " A: empty");
}

/* --- a new disc (core/disk_blank.h) ---------------------------------------------------------------- */

/* Drive d's chooser, listing the root with names (as list_done takes them), the cursor moved to "(new disc)". */
static void at_new_disc(unsigned d, const char *const *names, unsigned n) {
    show_cursor();
    if (d) event(ROTARY_CW);
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, d, "");
    list_done(names, n);
    for (unsigned i = 0; i < n + 3u; i++) /* to the top: past the entries and the three rows before them */
        event(ROTARY_CCW);
    if (unit.drive[d].present) event(ROTARY_CW); /* past (eject) */
    TEST_ASSERT_EQUAL_STRING_LEN("  (new disc)", u.screen.text[2u + u.cursor - u.top], 12);
}

static void test_new_disc_shows_its_format_and_turning_steps_through_them(void) {
    const char *names[] = {"a.imd"};
    at_new_disc(0, names, 1);
    row_is(2, UI_ATTR_CURSOR, "  (new disc)");
    row_is(14, UI_ATTR_FAINT, " Press: choose. Hold: back");
    event(ROTARY_PRESS);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));    /* only shows the format */
    row_is(2, UI_ATTR_CURSOR, "  New disc <DD 40>"); /* an empty drive that follows its image */
    row_is(14, UI_ATTR_FAINT, " Turn: SD, DD or QD. Press: make it");
    row_is(3, UI_ATTR_NORMAL, "  a.imd");
    event(ROTARY_CW);
    row_is(2, UI_ATTR_CURSOR, "  New disc <QD 80>");
    event(ROTARY_CW); /* stops at the last */
    row_is(2, UI_ATTR_CURSOR, "  New disc <QD 80>");
    event(ROTARY_CCW);
    event(ROTARY_CCW);
    row_is(2, UI_ATTR_CURSOR, "  New disc <SD 40>");
    event(ROTARY_CCW); /* and at the first */
    row_is(2, UI_ATTR_CURSOR, "  New disc <SD 40>");
    row_is(3, UI_ATTR_NORMAL, "  a.imd"); /* the cursor hasn't moved */
}

static void test_a_second_press_makes_the_disc_in_the_folder_shown_and_goes_home(void) {
    show_cursor();
    drive(1, "games/x.imd", DISK_IMAGE_IMD, 40, false);
    ui_set_unit(&u, &unit);
    event(ROTARY_CW);
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 1, "games");
    const char *names[] = {"x.imd"};
    list_done(names, 1);
    event(ROTARY_CCW);
    event(ROTARY_CCW); /* past ../ to (new disc) */
    row_is(3, UI_ATTR_CURSOR, "  (new disc)");
    event(ROTARY_PRESS);
    event(ROTARY_CW);
    event(ROTARY_PRESS);
    take(UI_REQ_NEW, 1, "games");
    TEST_ASSERT_EQUAL_UINT(DISK_BLANK_QD, req.choice);
    title_is(" RMFloppyEmulator");
    row_is(13, UI_ATTR_NORMAL, " B: making a QD 80 disc...");
    row_is(14, UI_ATTR_FAINT, " Working...");
    drive(1, "games/BLANK001.IMD", DISK_IMAGE_IMD, 80, false); /* the platform posts the unit before it is done */
    ui_set_unit(&u, &unit);
    ui_request_done(&u, true, NULL, now);
    row_is(13, UI_ATTR_NORMAL, " B: BLANK001.IMD");
    row_is(14, UI_ATTR_FAINT, " Turn, press: choose. Hold: settings");
}

static void test_a_new_disc_that_fails_says_why(void) {
    const char *names[] = {"a.imd"};
    at_new_disc(0, names, 1);
    event(ROTARY_PRESS);
    event(ROTARY_PRESS);
    take(UI_REQ_NEW, 0, "");
    TEST_ASSERT_EQUAL_UINT(DISK_BLANK_DD, req.choice);
    ui_request_done(&u, false, "the card is full", now);
    row_is(13, UI_ATTR_WARN, " A: the card is full");
}

static void test_a_long_press_leaves_the_format_then_goes_home(void) {
    const char *names[] = {"a.imd", "b.imd"};
    at_new_disc(0, names, 2);
    event(ROTARY_PRESS);
    event(ROTARY_LONG_PRESS);
    row_is(0, UI_ATTR_TITLE, " Drive A: choose an image");
    row_is(2, UI_ATTR_CURSOR, "  (new disc)");
    row_is(14, UI_ATTR_FAINT, " Press: choose. Hold: back");
    event(ROTARY_CW); /* turning moves the cursor again */
    row_is(3, UI_ATTR_CURSOR, "  a.imd");
    event(ROTARY_LONG_PRESS); /* on an image, the first offers to protect it */
    row_is(3, UI_ATTR_CURSOR, "  <Protect?>");
    event(ROTARY_LONG_PRESS);
    title_is(" RMFloppyEmulator");
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
}

static void test_the_format_is_forgotten_on_leaving(void) {
    const char *names[] = {"a.imd"};
    at_new_disc(0, names, 1);
    event(ROTARY_PRESS);
    event(ROTARY_CW);
    tick(UI_IDLE_MS); /* home, unchosen */
    title_is(" RMFloppyEmulator");
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    event(ROTARY_PRESS); /* shows the cursor */
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    list_done(names, 1);
    event(ROTARY_CCW);
    row_is(2, UI_ATTR_CURSOR, "  (new disc)");
}

/* The format starts at the drive's type (drive-a, drive-b), or for one that follows its image, at the image's. */
static void starts_at(unsigned d, const char *want) {
    const char *names[] = {"z.imd"};
    at_new_disc(d, names, 1);
    event(ROTARY_PRESS);
    char row[UI_COLS + 1];
    snprintf(row, sizeof row, "  New disc <%s>", want);
    row_is(u.cursor - u.top + 2u, UI_ATTR_CURSOR, row);
}

static void test_the_format_starts_at_a_fixed_drive_type(void) {
    unit.config.drive_type[1] = IDC_DRIVE_80_TRACK;
    ui_set_unit(&u, &unit);
    starts_at(1, "QD 80");
    setUp();
    unit.config.drive_type[0] = IDC_DRIVE_40_TRACK;
    drive(0, "q.imd", DISK_IMAGE_IMD, 80, false); /* the type wins over the image */
    ui_set_unit(&u, &unit);
    starts_at(0, "DD 40");
}

static void test_the_format_starts_at_the_images_for_a_drive_that_follows_it(void) {
    drive(0, "q.imd", DISK_IMAGE_IMD, 80, false);
    ui_set_unit(&u, &unit);
    starts_at(0, "QD 80");
    setUp();
    drive(0, "d.imd", DISK_IMAGE_HFE, 40, false);
    ui_set_unit(&u, &unit);
    starts_at(0, "DD 40");
}

static void test_a_folder_that_cannot_be_read_says_so(void) {
    show_cursor();
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    ui_request_done(&u, false, "FatFs 1", now);
    row_is(3, UI_ATTR_WARN, "  Can't read this folder");
}

static void test_a_long_press_goes_home(void) {
    show_cursor();
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    event(ROTARY_LONG_PRESS);
    title_is(" RMFloppyEmulator");
}

static void test_leaving_the_knob_alone_goes_home(void) {
    show_cursor();
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    list_done(NULL, 0);
    tick(UI_IDLE_MS - 1);
    row_is(0, UI_ATTR_TITLE, " Drive A: choose an image");
    tick(1);
    title_is(" RMFloppyEmulator");
}

static void test_a_list_that_comes_after_leaving_is_ignored(void) {
    show_cursor();
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    event(ROTARY_LONG_PRESS);
    const char *names[] = {"a.imd"};
    list_done(names, 1);
    title_is(" RMFloppyEmulator");
    event(ROTARY_PRESS); /* and choosing again asks again */
    take(UI_REQ_LIST, 0, "");
    row_is(3, UI_ATTR_FAINT, "  Reading the card...");
}

static void test_choosing_again_before_the_last_request_is_taken_is_refused(void) {
    show_cursor();
    event(ROTARY_PRESS); /* a LIST, not yet taken */
    event(ROTARY_LONG_PRESS);
    event(ROTARY_PRESS);
    title_is(" RMFloppyEmulator");
    row_is(13, UI_ATTR_WARN, " Busy: try again in a moment");
}

static void test_the_list_scrolls_to_keep_the_cursor_on_screen(void) {
    show_cursor();
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    const char *names[] = {"00.imd", "01.imd", "02.imd", "03.imd", "04.imd", "05.imd", "06.imd",
                           "07.imd", "08.imd", "09.imd", "10.imd", "11.imd", "12.imd"};
    list_done(names, 13);
    row_is(3, UI_ATTR_CURSOR, "  00.imd");
    row_is(12, UI_ATTR_NORMAL, "  09.imd"); /* 11 rows: (new disc), 00-09 */
    for (unsigned i = 0; i < 11; i++)
        event(ROTARY_CW);
    row_is(2, UI_ATTR_NORMAL, "  01.imd");
    row_is(12, UI_ATTR_CURSOR, "  11.imd");
    event(ROTARY_CW);
    event(ROTARY_CW); /* stops at the last */
    row_is(12, UI_ATTR_CURSOR, "  12.imd");
    for (unsigned i = 0; i < 12; i++)
        event(ROTARY_CCW);
    row_is(2, UI_ATTR_CURSOR, "  00.imd");
}

static void test_a_long_name_scrolls_once_under_the_cursor_and_ends_in_an_ellipsis_elsewhere(void) {
    show_cursor();
    /* 44 characters, 38 columns: 6 steps of 250 ms, after a 1 s pause; then 1 s at the end, back to the start */
    const char *name = "abcdefghijklmnopqrstuvwxyz0123456789ABCD.imd";
    TEST_ASSERT_EQUAL_size_t(44, strlen(name));
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    const char *names[] = {"a.imd", name};
    list_done(names, 2);
    row_is(4, UI_ATTR_NORMAL, "  abcdefghijklmnopqrstuvwxyz0123456789A\x03");
    event(ROTARY_CW);
    row_is(4, UI_ATTR_CURSOR, "  abcdefghijklmnopqrstuvwxyz0123456789A\x03");
    tick(UI_SCROLL_PAUSE_MS - 1);
    row_is(4, UI_ATTR_CURSOR, "  abcdefghijklmnopqrstuvwxyz0123456789A\x03");
    tick(1 + 3 * UI_SCROLL_STEP_MS);
    row_is(4, UI_ATTR_CURSOR, "  defghijklmnopqrstuvwxyz0123456789ABCD.");
    tick(3 * UI_SCROLL_STEP_MS); /* 2500 ms: 6 steps, the end */
    row_is(4, UI_ATTR_CURSOR, "  ghijklmnopqrstuvwxyz0123456789ABCD.imd");
    tick(UI_SCROLL_PAUSE_MS - 1); /* it stays for the pause */
    row_is(4, UI_ATTR_CURSOR, "  ghijklmnopqrstuvwxyz0123456789ABCD.imd");
    tick(1); /* 3500 ms = 2 x 1000 + 6 x 250: back to the start */
    row_is(4, UI_ATTR_CURSOR, "  abcdefghijklmnopqrstuvwxyz0123456789A\x03");
    tick(UI_SCROLL_PAUSE_MS + 3 * UI_SCROLL_STEP_MS); /* and stays */
    row_is(4, UI_ATTR_CURSOR, "  abcdefghijklmnopqrstuvwxyz0123456789A\x03");
}

static void test_too_many_to_list_is_noted(void) {
    show_cursor();
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    dirlist_clear(&list);
    TEST_ASSERT_TRUE(dirlist_add(&list, "a.imd", false, false));
    list.truncated = true;
    ui_request_done(&u, true, NULL, now);
    row_is(13, UI_ATTR_WARN, " Too many to list: some are left out");
}

/* --- drive lights and the command row ----------------------------------------------------------------- */

static ui_activity_t act;

/* A command for drive d has been served: its counts go up. */
static void served(unsigned d, uint8_t cmd, bool writes, int track) {
    act.commands++;
    act.busy = false;
    memset(&act.last, 0, sizeof act.last);
    act.last.stage = IDC_ACT_END;
    act.last.cmd = cmd;
    act.last.has_drive = true;
    act.last.drive = (uint8_t)d;
    act.last.has_track = track >= 0;
    act.last.track = (uint8_t)(track >= 0 ? track : 0);
    act.drive_commands[d]++;
    act.drive_writing[d] = writes;
    act.drive_has_track[d] = track >= 0;
    act.drive_track[d] = act.last.track;
    ui_set_activity(&u, &act, now);
}

static void test_a_read_lights_the_drive_with_its_track_then_goes_out(void) {
    memset(&act, 0, sizeof act);
    ui_set_activity(&u, &act, now);
    row_is(5, UI_ATTR_NORMAL, "");
    served(0, 0x02, false, 12);
    row_is(5, UI_ATTR_READ, "   reading, track 12");
    row_is(9, UI_ATTR_NORMAL, "");
    tick(UI_LIGHT_HOLD_MS - 1);
    row_is(5, UI_ATTR_READ, "   reading, track 12");
    tick(1);
    row_is(5, UI_ATTR_NORMAL, "");
}

static void test_a_write_lights_drive_b_and_a_command_without_a_track_says_only_what(void) {
    memset(&act, 0, sizeof act);
    served(1, 0x04, true, 3);
    row_is(9, UI_ATTR_WRITE, "   writing, track 3");
    served(1, 0x01, false, -1);
    row_is(9, UI_ATTR_READ, "   reading");
}

static void test_the_light_stays_on_while_a_command_is_being_served(void) {
    memset(&act, 0, sizeof act);
    act.commands = 1;
    act.busy = true;
    act.last.stage = IDC_ACT_DRIVE;
    act.last.cmd = 0x0C;
    act.last.has_drive = true;
    act.last.drive = 1;
    act.drive_commands[1] = 1;
    act.drive_writing[1] = true;
    act.drive_has_track[1] = true;
    act.drive_track[1] = 7;
    for (unsigned i = 0; i < 50; i++) { /* a format taking a second */
        now += 20;
        ui_set_activity(&u, &act, now);
        row_is(9, UI_ATTR_WRITE, "   writing, track 7");
    }
    act.busy = false;
    act.last.stage = IDC_ACT_END;
    now += UI_LIGHT_HOLD_MS;
    ui_set_activity(&u, &act, now);
    row_is(9, UI_ATTR_NORMAL, "");
}

static void test_commands_are_shown_only_with_show_commands(void) {
    memset(&act, 0, sizeof act);
    served(0, 0x02, false, 12);
    row_is(10, UI_ATTR_FAINT, "");
    ui_set_options(&u, true);
    act.last.side = 1;
    act.last.third = 5;
    ui_set_activity(&u, &act, now);
    /* " %02X %-14s %-15s#%lu" (core/ui.c, draw_command) */
    row_is(10, UI_ATTR_FAINT, " 02 read           A/1 T12 R5     #1");
}

static void test_the_command_row_names_sectors_counts_and_drive_less_commands(void) {
    ui_set_options(&u, true);
    memset(&act, 0, sizeof act);
    served(1, 0x0E, false, 4);
    act.last.third = 9;
    ui_set_activity(&u, &act, now);
    row_is(10, UI_ATTR_FAINT, " 0E read sector    B/0 T4 S9      #1");
    served(1, 0x0C, true, 7);
    act.last.third = 16;
    ui_set_activity(&u, &act, now);
    row_is(10, UI_ATTR_FAINT, " 0C format         B/0 T7 N16     #2");
    act.commands++;
    memset(&act.last, 0, sizeof act.last);
    act.last.cmd = 0x00;
    act.last.stage = IDC_ACT_END;
    ui_set_activity(&u, &act, now);
    row_is(10, UI_ATTR_FAINT, " 00 go fast                       #3");
}

static void test_a_command_just_started_leaves_the_last_one_shown(void) {
    ui_set_options(&u, true);
    memset(&act, 0, sizeof act);
    served(0, 0x02, false, 12);
    act.last.third = 5;
    ui_set_activity(&u, &act, now);
    act.commands++; /* the next read: its drive byte hasn't come */
    act.busy = true;
    memset(&act.last, 0, sizeof act.last);
    act.last.stage = IDC_ACT_START;
    act.last.cmd = 0x02;
    ui_set_activity(&u, &act, now);
    row_is(10, UI_ATTR_FAINT, " 02 read           A/0 T12 R5     #1");
    act.last.stage = IDC_ACT_DRIVE; /* now it has */
    act.last.has_drive = true;
    act.last.has_track = true;
    act.last.track = 13;
    act.last.third = 1;
    ui_set_activity(&u, &act, now);
    row_is(10, UI_ATTR_FAINT, " 02 read           A/0 T13 R1     #2");
}

/* --- the OLED's layouts (core/ui.h) ---------------------------------------------------------------------- */

static void oled(ui_layout_t layout) {
    ui_set_layout(&u, layout);
}

static void blank_from(unsigned first) {
    for (unsigned row = first; row < UI_ROWS; row++)
        row_is(row, UI_ATTR_NORMAL, "");
}

static void test_oled_64_home_has_each_drive_over_its_name_with_a_dot_and_a_status_line(void) {
    drive(0, "games/Dragon World.IMD", DISK_IMAGE_IMD, 40, false);
    drive(1, "work.hfe", DISK_IMAGE_HFE, 80, true);
    ui_set_unit(&u, &unit);
    oled(UI_LAYOUT_OLED_64);
    row_is(0, UI_ATTR_NORMAL, "A: \x02");           /* no cursor until the knob is used */
    row_is(1, UI_ATTR_NORMAL, " Dragon World.IMD"); /* its folder isn't shown; 17 columns after the space */
    row_is(2, UI_ATTR_NORMAL, "B: \x02 \x06");
    row_is(3, UI_ATTR_NORMAL, " work.hfe");
    row_is(4, UI_ATTR_FAINT, "A idle  B idle");
    blank_from(5);
}

static void test_oled_the_first_turn_shows_the_cursor_and_the_next_moves_it(void) {
    oled(UI_LAYOUT_OLED_64);
    event(ROTARY_CW);
    row_is(0, UI_ATTR_CURSOR, "A: \x02");
    row_is(1, UI_ATTR_CURSOR, " (empty)");
    row_is(2, UI_ATTR_NORMAL, "B: \x02");
    event(ROTARY_CW);
    row_is(0, UI_ATTR_NORMAL, "A: \x02");
    row_is(1, UI_ATTR_NORMAL, " (empty)");
    row_is(2, UI_ATTR_CURSOR, "B: \x02");
    row_is(3, UI_ATTR_CURSOR, " (empty)");
}

static void test_oled_the_cursor_hides_again_without_the_knob_and_comes_back_where_it_was(void) {
    oled(UI_LAYOUT_OLED_64);
    event(ROTARY_CW);
    event(ROTARY_CW); /* on B */
    tick(UI_CURSOR_MS - 1);
    row_is(2, UI_ATTR_CURSOR, "B: \x02");
    tick(1);
    row_is(2, UI_ATTR_NORMAL, "B: \x02");
    event(ROTARY_CCW); /* shows it, on B still */
    row_is(0, UI_ATTR_NORMAL, "A: \x02");
    row_is(2, UI_ATTR_CURSOR, "B: \x02");
}

static void test_oled_the_first_press_only_shows_the_cursor(void) {
    oled(UI_LAYOUT_OLED_64);
    event(ROTARY_PRESS);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    row_is(0, UI_ATTR_CURSOR, "A: \x02");
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
}

static void test_oled_the_dot_lights_and_the_status_line_says_what_and_where(void) {
    oled(UI_LAYOUT_OLED_64);
    memset(&act, 0, sizeof act);
    served(0, 0x02, false, 12);
    row_is(0, UI_ATTR_NORMAL, "A: \x01");
    row_is(2, UI_ATTR_NORMAL, "B: \x02");
    row_is(4, UI_ATTR_FAINT, "A read T12  B idle");
    served(1, 0x04, true, 79);
    served(0, 0x02, false, 79);
    row_is(4, UI_ATTR_FAINT, "A rd T79  B wr T79"); /* "A read T79 B write T79" is 22 */
    tick(UI_LIGHT_HOLD_MS);
    row_is(0, UI_ATTR_NORMAL, "A: \x02");
    row_is(4, UI_ATTR_FAINT, "A idle  B idle");
}

static void test_oled_show_commands_puts_the_last_command_on_the_status_line(void) {
    oled(UI_LAYOUT_OLED_64);
    ui_set_options(&u, true);
    memset(&act, 0, sizeof act);
    served(0, 0x02, false, 12);
    act.last.side = 1;
    act.last.third = 5;
    ui_set_activity(&u, &act, now);
    row_is(4, UI_ATTR_FAINT, "02 read A/1 T12 R5");
    served(1, 0x0E, false, 4); /* "0E read sector B/0 T4 S0" is 24: without the name */
    row_is(4, UI_ATTR_FAINT, "0E B/0 T4 S0");
    oled(UI_LAYOUT_OLED_32); /* 32 columns: with it */
    row_is(2, UI_ATTR_FAINT, "0E read sector B/0 T4 S0");
}

static void test_oled_no_card_or_rom_is_a_warning_on_the_status_line(void) {
    oled(UI_LAYOUT_OLED_64);
    unit.card = false;
    ui_set_unit(&u, &unit);
    row_is(4, UI_ATTR_WARN, "No SD card");
    unit.card = true;
    unit.rom = false;
    ui_set_unit(&u, &unit);
    row_is(4, UI_ATTR_WARN, "No IDC ROM");
}

static void test_oled_a_long_name_scrolls_once_when_the_cursor_comes_to_it_then_stays(void) {
    drive(0, "games/Dragon World 1985.IMD", DISK_IMAGE_IMD, 40, false); /* a 21-character name in 17: 4 steps */
    ui_set_unit(&u, &unit);
    oled(UI_LAYOUT_OLED_64);
    tick(UI_SCROLL_PAUSE_MS + 2 * UI_SCROLL_STEP_MS);
    row_is(1, UI_ATTR_NORMAL, " Dragon World 198\x03"); /* no cursor: still */
    event(ROTARY_CW);                                   /* the cursor comes to it */
    tick(UI_SCROLL_PAUSE_MS + 2 * UI_SCROLL_STEP_MS);
    row_is(1, UI_ATTR_CURSOR, " agon World 1985.I");
    tick(2 * UI_SCROLL_STEP_MS);
    row_is(1, UI_ATTR_CURSOR, " on World 1985.IMD"); /* the end */
    tick(UI_SCROLL_PAUSE_MS);
    row_is(1, UI_ATTR_CURSOR, " Dragon World 198\x03"); /* back to the start */
    tick(UI_SCROLL_PAUSE_MS + 2 * UI_SCROLL_STEP_MS);
    row_is(1, UI_ATTR_CURSOR, " Dragon World 198\x03"); /* and stays */
}

static void test_oled_64_choosing_has_a_title_three_rows_and_where_on_the_status_line(void) {
    drive(0, "games/b.imd", DISK_IMAGE_IMD, 40, false);
    ui_set_unit(&u, &unit);
    oled(UI_LAYOUT_OLED_64);
    event(ROTARY_PRESS); /* shows the cursor */
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "games");
    row_is(0, UI_ATTR_TITLE, "Image for A:");
    row_is(1, UI_ATTR_CURSOR, "  (eject)"); /* until the list comes */
    row_is(2, UI_ATTR_NORMAL, "  (new disc)");
    row_is(3, UI_ATTR_NORMAL, "  ../");
    row_is(4, UI_ATTR_FAINT, "/games");
    const char *names[] = {"c.imd", "a.imd", "b.imd"};
    list_done(names, 3);
    row_is(1, UI_ATTR_NORMAL, "  ../"); /* the cursor on b.imd: the list has moved to show it */
    row_is(2, UI_ATTR_NORMAL, "  a.imd");
    row_is(3, UI_ATTR_CURSOR, "* b.imd");
    row_is(4, UI_ATTR_FAINT, "/games         5 of 6");
    event(ROTARY_CW);
    row_is(1, UI_ATTR_NORMAL, "  a.imd");
    row_is(3, UI_ATTR_CURSOR, "  c.imd");
    row_is(4, UI_ATTR_FAINT, "/games         6 of 6");
    blank_from(5);
}

static void test_oled_a_long_name_in_the_list_scrolls_once(void) {
    oled(UI_LAYOUT_OLED_64);
    event(ROTARY_PRESS);
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    const char *names[] = {"Flowers of Crystal.hfe"}; /* 22 characters in 16: 6 steps */
    list_done(names, 1);
    row_is(1, UI_ATTR_NORMAL, "  (new disc)");
    row_is(2, UI_ATTR_CURSOR, "  Flowers of Crys\x03");
    tick(UI_SCROLL_PAUSE_MS + 6 * UI_SCROLL_STEP_MS);
    row_is(2, UI_ATTR_CURSOR, "  s of Crystal.hfe");
    tick(UI_SCROLL_PAUSE_MS);
    row_is(2, UI_ATTR_CURSOR, "  Flowers of Crys\x03");
    tick(UI_SCROLL_PAUSE_MS + 3 * UI_SCROLL_STEP_MS);
    row_is(2, UI_ATTR_CURSOR, "  Flowers of Crys\x03");
}

static void test_oled_a_long_folder_is_cut_from_the_left(void) {
    oled(UI_LAYOUT_OLED_64);
    drive(0, "abcdefghij/klmnopqrst/x.imd", DISK_IMAGE_IMD, 40, false);
    ui_set_unit(&u, &unit);
    event(ROTARY_PRESS);
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "abcdefghij/klmnopqrst");
    const char *names[] = {"x.imd"};
    list_done(names, 1);
    row_is(4, UI_ATTR_FAINT, "/~j/klmnopqrst 4 of 4"); /* 21 columns: "/", "~" and 12 of the folder, "4 of 4" */
}

static void test_oled_a_long_message_scrolls_once_on_the_status_line(void) {
    drive(1, "x.imd", DISK_IMAGE_IMD, 40, false);
    ui_set_unit(&u, &unit);
    oled(UI_LAYOUT_OLED_64);
    event(ROTARY_PRESS);
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    const char *names[] = {"x.imd"};
    list_done(names, 1);
    event(ROTARY_PRESS); /* "That image is in drive B": 24 characters in 21 */
    row_is(4, UI_ATTR_WARN, "That image is in driv");
    tick(UI_SCROLL_PAUSE_MS + 3 * UI_SCROLL_STEP_MS);
    row_is(4, UI_ATTR_WARN, "t image is in drive B");
}

static void test_oled_too_many_to_list_is_on_the_status_line(void) {
    oled(UI_LAYOUT_OLED_64);
    event(ROTARY_PRESS);
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    dirlist_clear(&list);
    TEST_ASSERT_TRUE(dirlist_add(&list, "a.imd", false, false));
    list.truncated = true;
    ui_request_done(&u, true, NULL, now);
    row_is(4, UI_ATTR_WARN, "Too many to list");
}

static void test_oled_coming_home_from_choosing_shows_the_cursor_but_leaving_by_time_does_not(void) {
    oled(UI_LAYOUT_OLED_64);
    event(ROTARY_PRESS);
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    event(ROTARY_LONG_PRESS);
    row_is(0, UI_ATTR_CURSOR, "A: \x02");
    event(ROTARY_PRESS);
    tick(UI_IDLE_MS);
    row_is(0, UI_ATTR_NORMAL, "A: \x02");
}

static void test_oled_32_home_has_a_row_a_drive_and_a_wide_status_line(void) {
    drive(0, "games/Dragon World.IMD", DISK_IMAGE_IMD, 40, false);
    ui_set_unit(&u, &unit);
    oled(UI_LAYOUT_OLED_32);
    row_is(0, UI_ATTR_NORMAL, "A\x02 Dragon World.I\x03"); /* 15 columns after "A* " */
    row_is(1, UI_ATTR_NORMAL, "B\x02 (empty)");
    row_is(2, UI_ATTR_FAINT, "A idle  B idle");
    blank_from(3);
    event(ROTARY_CW);
    row_is(0, UI_ATTR_CURSOR, "A\x02 Dragon World.I\x03");
    memset(&act, 0, sizeof act);
    served(1, 0x04, true, 79);
    served(0, 0x02, false, 79);
    row_is(1, UI_ATTR_NORMAL, "B\x01 (empty)");
    row_is(2, UI_ATTR_FAINT, "A read T79  B write T79"); /* 32 columns: the long form fits */
}

static void test_oled_32_choosing_has_two_rows_and_the_drive_on_the_status_line(void) {
    oled(UI_LAYOUT_OLED_32);
    event(ROTARY_PRESS);
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    const char *names[] = {"games/", "b.imd", "a.imd"};
    list_done(names, 3);
    row_is(0, UI_ATTR_NORMAL, "  (new disc)");
    row_is(1, UI_ATTR_CURSOR, "  games/"); /* folders first */
    row_is(2, UI_ATTR_FAINT, "A: /                      2 of 4");
    event(ROTARY_CW);
    event(ROTARY_CW);
    row_is(0, UI_ATTR_NORMAL, "  a.imd");
    row_is(1, UI_ATTR_CURSOR, "  b.imd");
    row_is(2, UI_ATTR_FAINT, "A: /                      4 of 4");
    blank_from(3);
}

static void test_oled_new_disc_fits_its_row(void) {
    oled(UI_LAYOUT_OLED_64);
    event(ROTARY_PRESS); /* shows the cursor */
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    const char *names[] = {"a.imd"};
    list_done(names, 1);
    event(ROTARY_CCW);
    row_is(1, UI_ATTR_CURSOR, "  (new disc)");
    event(ROTARY_PRESS);
    event(ROTARY_CW);
    row_is(1, UI_ATTR_CURSOR, "  New disc <QD 80>"); /* all 18 columns */
}

static void test_changing_the_layout_redraws_every_row(void) {
    ui_drawn(&u);
    oled(UI_LAYOUT_OLED_64);
    TEST_ASSERT_EQUAL_HEX32((1u << UI_ROWS) - 1u, u.screen.dirty);
    ui_drawn(&u);
    oled(UI_LAYOUT_TFT);
    TEST_ASSERT_EQUAL_HEX32((1u << UI_ROWS) - 1u, u.screen.dirty);
    title_is(" RMFloppyEmulator");
}

/* --- settings (core/ui.h; docs/sd-card.md, "Settings") ------------------------------------------------------ */

static void take_set(config_item_t item, unsigned choice) {
    TEST_ASSERT_TRUE(ui_take_request(&u, &req));
    TEST_ASSERT_EQUAL(UI_REQ_SET, req.kind);
    TEST_ASSERT_EQUAL(item, req.item);
    TEST_ASSERT_EQUAL_UINT(choice, req.choice);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
}

/* The platform has set it, posted the settings, then said it was done (pico/panel.c's order). */
static void set_done(config_item_t item, unsigned choice) {
    config_item_set(&unit.config, item, choice);
    ui_set_unit(&u, &unit);
    ui_request_done(&u, true, NULL, now);
}

static void test_a_long_press_at_home_opens_the_settings_with_each_value(void) {
    event(ROTARY_LONG_PRESS); /* the cursor was hidden: a long press needn't show it first */
    title_is(" Settings");
    row_is(1, UI_ATTR_FAINT, " RMFE.CFG: usb-storage");
    row_is(2, UI_ATTR_CURSOR, "  USB storage  no");
    row_is(3, UI_ATTR_NORMAL, "  Write-prot   no");
    row_is(4, UI_ATTR_NORMAL, "  Startup      last");
    row_is(5, UI_ATTR_NORMAL, "  Drive A      auto");
    row_is(6, UI_ATTR_NORMAL, "  Drive B      auto");
    row_is(7, UI_ATTR_NORMAL, "  Screen off   1 min");
    row_is(8, UI_ATTR_NORMAL, "  Show cmds    no");
    row_is(9, UI_ATTR_NORMAL, "  Show discs   no"); /* setUp's */
    row_is(10, UI_ATTR_NORMAL, "  Knob         full");
    tft_row(11, UI_ATTR_NORMAL, "  Rotate 180   no", UI_MORE_DOWN); /* the link's and the flash's are below */
    row_is(12, UI_ATTR_FAINT, " (C) 2026 Daniel Jameson, GPLv3+");
    row_is(14, UI_ATTR_FAINT, " Press: change. Hold: back");
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
}

static void test_the_screen_off_option_steps_through_its_times(void) {
    event(ROTARY_LONG_PRESS);
    for (unsigned i = 0; i < 5; i++)
        event(ROTARY_CW);
    row_is(1, UI_ATTR_FAINT, " RMFE.CFG: display-off-secs");
    event(ROTARY_PRESS);
    event(ROTARY_CCW);
    event(ROTARY_CCW);
    static const char *const want[] = {"<10 s>", "<30 s>", "<1 min>", "<2 min>", "<4 min>", "<never>"};
    for (unsigned k = 0; k < 6; k++) {
        char row[UI_COLS + 1];
        snprintf(row, sizeof row, "  Screen off   %s", want[k]);
        row_is(7, UI_ATTR_CURSOR, row);
        event(ROTARY_CW);
    }
    event(ROTARY_PRESS);
    take_set(CONFIG_ITEM_DISPLAY_OFF, 5);
}

static void test_settings_show_the_values_in_force(void) {
    config_item_set(&unit.config, CONFIG_ITEM_DRIVE_B, 2);
    config_item_set(&unit.config, CONFIG_ITEM_ROTARY, 5);
    unit.config.fast_baud = 9600; /* no choice of the menu's */
    ui_set_unit(&u, &unit);
    event(ROTARY_LONG_PRESS);
    row_is(6, UI_ATTR_NORMAL, "  Drive B      80");
    row_is(10, UI_ATTR_NORMAL, "  Knob         quarter rev");
    for (unsigned i = 0; i < 10; i++)
        event(ROTARY_CW); /* the first row out of sight */
    tft_row(11, UI_ATTR_CURSOR, "  Fast baud    ?", UI_MORE_DOWN);
}

static void test_turning_picks_an_option_and_names_its_key_and_stops_at_the_ends(void) {
    event(ROTARY_LONG_PRESS);
    event(ROTARY_CCW);
    row_is(2, UI_ATTR_CURSOR, "  USB storage  no");
    event(ROTARY_CW);
    event(ROTARY_CW);
    row_is(2, UI_ATTR_NORMAL, "  USB storage  no");
    row_is(4, UI_ATTR_CURSOR, "  Startup      last");
    row_is(1, UI_ATTR_FAINT, " RMFE.CFG: image-on-startup");
    for (unsigned i = 0; i < 9; i++)
        event(ROTARY_CW);
    tft_row(2, UI_ATTR_NORMAL, "  Startup      last", UI_MORE_UP); /* scrolled two rows */
    tft_row(11, UI_ATTR_CURSOR, "  Boot baud    125000", UI_MORE_DOWN);
    row_is(1, UI_ATTR_FAINT, " RMFE.CFG: boot-baud");
    for (unsigned i = 0; i < 10; i++)
        event(ROTARY_CW); /* on to the flash's rows and the firmware's, scrolling, and no further */
    tft_row(2, UI_ATTR_NORMAL, "  Show cmds    no", UI_MORE_UP);
    row_is(5, UI_ATTR_NORMAL, "  Rotate 180   no");
    row_is(7, UI_ATTR_NORMAL, "  Boot baud    125000");
    row_is(8, UI_ATTR_NORMAL, "  Settings     card");
    row_is(9, UI_ATTR_NORMAL, "  Save to flash");
    row_is(10, UI_ATTR_NORMAL, "  Clear flash");
    row_is(11, UI_ATTR_CURSOR, "  Firmware     none"); /* the last: nothing below */
    row_is(12, UI_ATTR_FAINT, " (C) 2026 Daniel Jameson, GPLv3+");
    row_is(1, UI_ATTR_FAINT, " Update from the SD card (now v" RMFE_VERSION ")");
}

static void test_press_changes_a_value_with_the_knob_and_press_again_saves_it(void) {
    event(ROTARY_LONG_PRESS);
    event(ROTARY_PRESS);
    row_is(2, UI_ATTR_CURSOR, "  USB storage  <no>");
    row_is(14, UI_ATTR_FAINT, " Turn: change. Press: save. Hold: cancel");
    event(ROTARY_CW); /* no is the last: stays */
    row_is(2, UI_ATTR_CURSOR, "  USB storage  <no>");
    event(ROTARY_CCW);
    event(ROTARY_CCW);
    row_is(2, UI_ATTR_CURSOR, "  USB storage  <yes>");
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    event(ROTARY_PRESS);
    take_set(CONFIG_ITEM_USB_STORAGE, 0);
    row_is(2, UI_ATTR_CURSOR, "  USB storage  yes"); /* the value being saved */
    row_is(13, UI_ATTR_NORMAL, " Saving...");
    row_is(14, UI_ATTR_FAINT, " Press: change. Hold: back");
    tick(UI_MESSAGE_MS); /* stays while it is under way */
    row_is(13, UI_ATTR_NORMAL, " Saving...");
    set_done(CONFIG_ITEM_USB_STORAGE, 0);
    row_is(2, UI_ATTR_CURSOR, "  USB storage  yes");
    row_is(13, UI_ATTR_NORMAL, " USB storage: yes");
}

static void test_each_choice_of_a_list_is_stepped_through(void) {
    event(ROTARY_LONG_PRESS);
    for (unsigned i = 0; i < 8; i++)
        event(ROTARY_CW); /* the knob */
    event(ROTARY_PRESS);
    static const char *const want[] = {"<full>", "<half>", "<quarter>", "<full rev>", "<half rev>", "<quarter rev>"};
    for (unsigned k = 0; k < 6; k++) {
        char row[UI_COLS + 1];
        snprintf(row, sizeof row, "  Knob         %s", want[k]);
        row_is(10, UI_ATTR_CURSOR, row);
        event(ROTARY_CW);
    }
    row_is(10, UI_ATTR_CURSOR, "  Knob         <quarter rev>");
    event(ROTARY_PRESS);
    take_set(CONFIG_ITEM_ROTARY, 5);
}

static void test_pressing_on_the_value_already_set_saves_nothing(void) {
    event(ROTARY_LONG_PRESS);
    event(ROTARY_PRESS);
    event(ROTARY_CCW);
    event(ROTARY_CW); /* back to no */
    event(ROTARY_PRESS);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    row_is(2, UI_ATTR_CURSOR, "  USB storage  no");
    row_is(13, UI_ATTR_NORMAL, "");
}

static void test_a_long_press_cancels_a_change_and_another_goes_home(void) {
    event(ROTARY_LONG_PRESS);
    event(ROTARY_PRESS);
    event(ROTARY_CCW);
    event(ROTARY_LONG_PRESS);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    row_is(2, UI_ATTR_CURSOR, "  USB storage  no");
    title_is(" Settings");
    event(ROTARY_LONG_PRESS);
    title_is(" RMFloppyEmulator");
    row_is(2, UI_ATTR_CURSOR, "A: (empty)"); /* home, with the cursor shown */
}

static void test_a_failed_save_says_why(void) {
    event(ROTARY_LONG_PRESS);
    event(ROTARY_CW);
    event(ROTARY_PRESS);
    event(ROTARY_CCW);
    event(ROTARY_PRESS);
    take_set(CONFIG_ITEM_WRITE_PROTECT, 0);
    config_item_set(&unit.config, CONFIG_ITEM_WRITE_PROTECT, 0); /* set, but not written */
    ui_set_unit(&u, &unit);
    ui_request_done(&u, false, "not saved on the card", now);
    row_is(13, UI_ATTR_WARN, " not saved on the card");
    row_is(3, UI_ATTR_CURSOR, "  Write-prot   yes");
}

static void test_saving_again_before_the_last_is_done_is_refused(void) {
    event(ROTARY_LONG_PRESS);
    event(ROTARY_PRESS);
    event(ROTARY_CCW);
    event(ROTARY_PRESS);
    take_set(CONFIG_ITEM_USB_STORAGE, 0);
    event(ROTARY_CW);
    event(ROTARY_PRESS);
    event(ROTARY_CCW);
    event(ROTARY_PRESS);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    row_is(13, UI_ATTR_WARN, " Busy: try again in a moment");
    row_is(3, UI_ATTR_CURSOR, "  Write-prot   <yes>"); /* still being changed */
}

static void test_leaving_the_settings_alone_goes_home(void) {
    event(ROTARY_LONG_PRESS);
    event(ROTARY_PRESS);
    tick(UI_IDLE_MS - 1);
    title_is(" Settings");
    tick(1);
    title_is(" RMFloppyEmulator");
    row_is(2, UI_ATTR_NORMAL, "A: (empty)");
    event(ROTARY_LONG_PRESS);
    row_is(2, UI_ATTR_CURSOR, "  USB storage  no"); /* not still being changed */
}

static void test_while_the_card_is_on_usb_only_usb_storage_changes_and_no_image_can_be_chosen(void) {
    unit.card = false;
    unit.usb = true;
    ui_set_unit(&u, &unit);
    row_is(11, UI_ATTR_WARN, " On USB: eject it on the PC to use it");
    show_cursor();
    event(ROTARY_PRESS);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    row_is(13, UI_ATTR_WARN, " The card is on USB");
    event(ROTARY_LONG_PRESS);
    event(ROTARY_CW);
    event(ROTARY_PRESS);
    row_is(3, UI_ATTR_CURSOR, "  Write-prot   no");
    row_is(13, UI_ATTR_WARN, " The card is on USB");
    event(ROTARY_CCW);
    event(ROTARY_PRESS);
    row_is(2, UI_ATTR_CURSOR, "  USB storage  <no>");
}

static void test_oled_64_settings_have_a_title_three_rows_and_the_key_on_the_status_line(void) {
    oled(UI_LAYOUT_OLED_64);
    event(ROTARY_LONG_PRESS);
    char title[UI_OLED_COLS + 1];
    snprintf(title, sizeof title, "Settings%*s", (int)(UI_OLED_COLS - strlen("Settings")), "v" RMFE_VERSION);
    row_is(0, UI_ATTR_TITLE, title);                       /* the version at the right of the 18 columns */
    oled_row(1, UI_ATTR_CURSOR, "USB storage    no", ' '); /* the value ends a column short: the marker's */
    oled_row(2, UI_ATTR_NORMAL, "Write-prot     no", ' ');
    oled_row(3, UI_ATTR_NORMAL, "Startup      last", UI_MORE_DOWN);
    row_is(4, UI_ATTR_FAINT, "(C) 2026 Daniel James"); /* the copyright, its first 21 columns, until the knob */
    blank_from(5);
    event(ROTARY_PRESS);
    oled_row(1, UI_ATTR_CURSOR, "USB storage  <no>", ' ');
    row_is(4, UI_ATTR_FAINT, "usb-storage");
    event(ROTARY_LONG_PRESS);
    for (unsigned i = 0; i < 8; i++)
        event(ROTARY_CW);
    oled_row(1, UI_ATTR_NORMAL, "Show cmds      no", UI_MORE_UP);
    oled_row(2, UI_ATTR_NORMAL, "Show discs     no", ' ');
    oled_row(3, UI_ATTR_CURSOR, "Knob         full", UI_MORE_DOWN);
    row_is(4, UI_ATTR_FAINT, "rotary");
    event(ROTARY_PRESS);
    for (unsigned i = 0; i < 5; i++)
        event(ROTARY_CW);
    row_is(3, UI_ATTR_CURSOR, "Knob <quarter rev>"); /* needs every column: no marker while it is changed */
    event(ROTARY_LONG_PRESS);
    oled_row(3, UI_ATTR_CURSOR, "Knob         full", UI_MORE_DOWN);
}

static void test_oled_32_settings_have_two_rows_and_the_key_on_the_status_line(void) {
    oled(UI_LAYOUT_OLED_32);
    event(ROTARY_LONG_PRESS);
    row_is(2, UI_ATTR_FAINT, "v" RMFE_VERSION " (C) 2026 Daniel Jameson"); /* until the knob */
    event(ROTARY_CW);
    event(ROTARY_CW);
    oled_row(0, UI_ATTR_NORMAL, "Write-prot     no", UI_MORE_UP);
    oled_row(1, UI_ATTR_CURSOR, "Startup      last", UI_MORE_DOWN);
    row_is(2, UI_ATTR_FAINT, "image-on-startup");
    blank_from(3);
}

static void test_oled_the_card_on_usb_is_a_warning_on_the_status_line(void) {
    oled(UI_LAYOUT_OLED_64);
    unit.card = false;
    unit.usb = true;
    ui_set_unit(&u, &unit);
    row_is(4, UI_ATTR_WARN, "On USB: eject on PC");
}

/* --- the OLED's splash (ui_splash) --------------------------------------------------------------------- */

static void test_oled_64_splash_shows_name_version_and_copyright_then_home(void) {
    oled(UI_LAYOUT_OLED_64);
    ui_splash(&u, now);
    row_is(0, UI_ATTR_NORMAL, "RMFloppyEmulator");
    row_is(1, UI_ATTR_NORMAL, "v" RMFE_VERSION);
    row_is(2, UI_ATTR_NORMAL, "(C) 2026");
    row_is(3, UI_ATTR_NORMAL, "Daniel Jameson");
    row_is(4, UI_ATTR_FAINT, "GPL-3.0-or-later");
    blank_from(5);
    tick(UI_SPLASH_MS - 1);
    row_is(0, UI_ATTR_NORMAL, "RMFloppyEmulator");
    tick(1);
    row_is(0, UI_ATTR_NORMAL, "A: \x02");
    row_is(4, UI_ATTR_FAINT, "A idle  B idle");
}

static void test_oled_32_splash_fits_two_rows_and_the_status_line(void) {
    oled(UI_LAYOUT_OLED_32);
    ui_splash(&u, now);
    row_is(0, UI_ATTR_NORMAL, "RMFloppyEmulator");
    row_is(1, UI_ATTR_NORMAL, "v" RMFE_VERSION " (C) 2026");
    row_is(2, UI_ATTR_FAINT, "Daniel Jameson, GPL-3.0-or-later");
    blank_from(3);
}

static void test_oled_the_knob_ends_the_splash_and_does_nothing_else(void) {
    oled(UI_LAYOUT_OLED_64);
    ui_splash(&u, now);
    event(ROTARY_LONG_PRESS); /* would open the settings */
    row_is(0, UI_ATTR_NORMAL, "A: \x02");
    TEST_ASSERT_EQUAL(UI_HOME, u.mode);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
}

static void test_the_tft_has_no_splash(void) {
    ui_splash(&u, now);
    title_is(" RMFloppyEmulator");
    event(ROTARY_LONG_PRESS);
    title_is(" Settings");
}

/* --- the PC's light, while the card is on USB ---------------------------------------------------------- */

static void on_usb(void) {
    memset(&act, 0, sizeof act);
    ui_set_activity(&u, &act, now);
    unit.card = false;
    unit.usb = true;
    ui_set_unit(&u, &unit);
}

static void pc_reads(void) {
    act.usb_reads++;
    ui_set_activity(&u, &act, now);
}

static void pc_writes(void) {
    act.usb_writes++;
    ui_set_activity(&u, &act, now);
}

static void test_a_pc_read_lights_the_usb_row_then_goes_out(void) {
    on_usb();
    row_is(12, UI_ATTR_NORMAL, "");
    pc_reads();
    row_is(11, UI_ATTR_WARN, " On USB: eject it on the PC to use it");
    row_is(12, UI_ATTR_READ, " PC reading the card");
    tick(UI_LIGHT_HOLD_MS - 1);
    row_is(12, UI_ATTR_READ, " PC reading the card");
    tick(1);
    row_is(12, UI_ATTR_NORMAL, "");
}

static void test_a_pc_write_lights_it_as_writing_and_each_access_keeps_it_lit(void) {
    on_usb();
    pc_writes();
    row_is(12, UI_ATTR_WRITE, " PC writing to the card");
    tick(UI_LIGHT_HOLD_MS - 1);
    pc_writes();
    tick(UI_LIGHT_HOLD_MS - 1);
    row_is(12, UI_ATTR_WRITE, " PC writing to the card");
    pc_reads();
    row_is(12, UI_ATTR_READ, " PC reading the card");
    act.usb_reads++;
    act.usb_writes++; /* both since the last look: a write */
    ui_set_activity(&u, &act, now);
    row_is(12, UI_ATTR_WRITE, " PC writing to the card");
}

static void test_the_pc_light_goes_out_when_the_card_comes_back(void) {
    on_usb();
    pc_reads();
    unit.usb = false;
    unit.card = true;
    ui_set_unit(&u, &unit);
    row_is(12, UI_ATTR_NORMAL, "");
}

static void test_without_reads_or_writes_the_pc_light_stays_out(void) {
    on_usb();
    tick(5000);
    ui_set_activity(&u, &act, now);
    row_is(12, UI_ATTR_NORMAL, "");
}

static void test_oled_the_pc_light_is_on_the_status_line(void) {
    oled(UI_LAYOUT_OLED_64);
    on_usb();
    row_is(4, UI_ATTR_WARN, "On USB: eject on PC");
    pc_reads();
    row_is(4, UI_ATTR_WARN, "On USB: PC reading");
    pc_writes();
    row_is(4, UI_ATTR_WARN, "On USB: PC writing");
    tick(UI_LIGHT_HOLD_MS);
    row_is(4, UI_ATTR_WARN, "On USB: eject on PC");
    oled(UI_LAYOUT_OLED_32);
    pc_reads();
    row_is(2, UI_ATTR_WARN, "On USB: PC reading");
}

/* --- the display going dark (display-off-secs) ---------------------------------------------------------- */

/* FlashFloppy's default display-off-secs is 60 (docs/sd-card.md): dark a minute after the last thing that happened,
 * which is just now (setUp's unit, or the test's last step). */
static void go_dark(void) {
    tick(60000u - 1u);
    TEST_ASSERT_TRUE(ui_display_on(&u));
    tick(1);
    TEST_ASSERT_FALSE(ui_display_on(&u));
}

static void test_the_display_goes_dark_a_minute_after_anything_happened(void) {
    TEST_ASSERT_TRUE(ui_display_on(&u));
    go_dark();
    tick(600000);
    TEST_ASSERT_FALSE(ui_display_on(&u));
}

static void test_the_knob_in_the_dark_only_lights_it(void) {
    go_dark();
    ui_screen_t before = u.screen;
    event(ROTARY_LONG_PRESS); /* would open the settings */
    TEST_ASSERT_TRUE(ui_display_on(&u));
    TEST_ASSERT_EQUAL(UI_HOME, u.mode);
    TEST_ASSERT_EQUAL_MEMORY(before.text, u.screen.text, sizeof before.text);
    event(ROTARY_LONG_PRESS); /* lit: it does */
    TEST_ASSERT_EQUAL(UI_SETTINGS, u.mode);
}

static void test_the_knob_keeps_it_lit_for_another_minute(void) {
    tick(50000);
    event(ROTARY_CW);
    go_dark();
}

static void test_a_drive_light_lights_it_and_it_goes_dark_a_minute_after(void) {
    memset(&act, 0, sizeof act);
    ui_set_activity(&u, &act, now);
    go_dark();
    served(1, 0x02, false, 12);
    TEST_ASSERT_TRUE(ui_display_on(&u));
    go_dark();
}

static void test_it_stays_lit_while_a_command_is_being_served(void) {
    memset(&act, 0, sizeof act);
    act.commands = 1;
    act.busy = true;
    act.last.stage = IDC_ACT_DRIVE;
    act.last.has_drive = true;
    act.last.drive = 0;
    for (unsigned i = 0; i < 4000; i++) { /* 80 s, a tick every 20 ms */
        now += 20;
        ui_set_activity(&u, &act, now);
        ui_tick(&u, now);
        TEST_ASSERT_TRUE(ui_display_on(&u));
    }
}

static void test_it_stays_lit_while_a_request_is_served_and_its_answer_shows(void) {
    show_cursor();
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    tick(120000);
    TEST_ASSERT_TRUE(ui_display_on(&u));
    list_done(NULL, 0);
    go_dark();
}

static void test_the_pc_light_lights_it(void) {
    on_usb();
    go_dark();
    pc_reads();
    TEST_ASSERT_TRUE(ui_display_on(&u));
}

static void test_a_change_in_what_the_unit_holds_lights_it_and_the_same_again_does_not(void) {
    go_dark();
    ui_set_unit(&u, &unit);
    TEST_ASSERT_FALSE(ui_display_on(&u));
    unit.card = false;
    ui_set_unit(&u, &unit);
    TEST_ASSERT_TRUE(ui_display_on(&u));
}

static void test_display_off_secs_sets_the_time_and_255_is_never(void) {
    unit.config.display_off_secs = 10;
    ui_set_unit(&u, &unit);
    tick(9999);
    TEST_ASSERT_TRUE(ui_display_on(&u));
    tick(1);
    TEST_ASSERT_FALSE(ui_display_on(&u));
    unit.config.display_off_secs = 0; /* as soon as nothing is happening */
    ui_set_unit(&u, &unit);
    TEST_ASSERT_TRUE(ui_display_on(&u));
    tick(0);
    TEST_ASSERT_FALSE(ui_display_on(&u));
    unit.config.display_off_secs = CONFIG_DISPLAY_OFF_NEVER;
    ui_set_unit(&u, &unit);
    for (unsigned i = 0; i < 100; i++) {
        tick(3600000);
        TEST_ASSERT_TRUE(ui_display_on(&u));
    }
}

/* --- the settings kept in the Pico's flash (core/saved_config.h) ---------------------------------------------- */

/* Opens the settings and goes to one of the flash's rows: 0 Settings, 1 Save, 2 Clear. The options' rows come
 * first. */
static void to_flash_row(unsigned k) {
    event(ROTARY_LONG_PRESS);
    for (unsigned i = 0; i < CONFIG_ITEM_COUNT + k; i++)
        event(ROTARY_CW);
}

static void take_flash(ui_flash_op_t op) {
    TEST_ASSERT_TRUE(ui_take_request(&u, &req));
    TEST_ASSERT_EQUAL(UI_REQ_FLASH, req.kind);
    TEST_ASSERT_EQUAL(op, req.flash_op);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
}

static void test_the_settings_row_says_where_they_come_from_and_switches_to_flash(void) {
    to_flash_row(0);
    tft_row(11, UI_ATTR_CURSOR, "  Settings     card", UI_MORE_DOWN);
    row_is(1, UI_ATTR_FAINT, " From RMFE.CFG, or the Pico's flash");
    event(ROTARY_PRESS);
    tft_row(11, UI_ATTR_CURSOR, "  Settings     <card>", UI_MORE_DOWN);
    row_is(14, UI_ATTR_FAINT, " Turn: change. Press: save. Hold: cancel");
    event(ROTARY_CW);
    tft_row(11, UI_ATTR_CURSOR, "  Settings     <flash>", UI_MORE_DOWN);
    event(ROTARY_CW); /* the last */
    tft_row(11, UI_ATTR_CURSOR, "  Settings     <flash>", UI_MORE_DOWN);
    event(ROTARY_PRESS);
    take_flash(UI_FLASH_USE_FLASH);
    tft_row(11, UI_ATTR_CURSOR, "  Settings     flash", UI_MORE_DOWN); /* the one asked for, while it is under way */
    row_is(13, UI_ATTR_NORMAL, " Saving...");
    unit.flash_saved = true;
    unit.from_flash = true;
    ui_set_unit(&u, &unit);
    ui_request_done(&u, true, NULL, now);
    tft_row(11, UI_ATTR_CURSOR, "  Settings     flash", UI_MORE_DOWN);
    row_is(13, UI_ATTR_NORMAL, " Settings: from flash");
}

static void test_the_settings_row_switches_back_to_the_card(void) {
    unit.flash_saved = true;
    unit.from_flash = true;
    ui_set_unit(&u, &unit);
    to_flash_row(0);
    tft_row(11, UI_ATTR_CURSOR, "  Settings     flash", UI_MORE_DOWN);
    event(ROTARY_PRESS);
    event(ROTARY_CCW);
    event(ROTARY_PRESS);
    take_flash(UI_FLASH_USE_CARD);
    unit.from_flash = false;
    ui_set_unit(&u, &unit);
    ui_request_done(&u, true, NULL, now);
    tft_row(11, UI_ATTR_CURSOR, "  Settings     card", UI_MORE_DOWN);
    row_is(13, UI_ATTR_NORMAL, " Settings: from RMFE.CFG");
}

static void test_pressing_on_the_source_already_in_use_asks_nothing(void) {
    to_flash_row(0);
    event(ROTARY_PRESS);
    event(ROTARY_PRESS);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    tft_row(11, UI_ATTR_CURSOR, "  Settings     card", UI_MORE_DOWN);
}

static void test_with_the_settings_from_flash_the_options_name_the_flash(void) {
    unit.flash_saved = true;
    unit.from_flash = true;
    ui_set_unit(&u, &unit);
    event(ROTARY_LONG_PRESS);
    row_is(1, UI_ATTR_FAINT, " Flash: usb-storage");
}

static void test_save_is_armed_by_a_press_and_done_by_another(void) {
    to_flash_row(1);
    tft_row(11, UI_ATTR_CURSOR, "  Save to flash", UI_MORE_DOWN);
    row_is(1, UI_ATTR_FAINT, " Keep these in the Pico's flash");
    event(ROTARY_PRESS);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    tft_row(11, UI_ATTR_CURSOR, "  <Save to flash?>", UI_MORE_DOWN);
    row_is(14, UI_ATTR_FAINT, " Press: do it. Hold: cancel");
    event(ROTARY_CW); /* turning changes nothing */
    tft_row(11, UI_ATTR_CURSOR, "  <Save to flash?>", UI_MORE_DOWN);
    event(ROTARY_PRESS);
    take_flash(UI_FLASH_SAVE);
    tft_row(11, UI_ATTR_CURSOR, "  Save to flash", UI_MORE_DOWN);
    row_is(13, UI_ATTR_NORMAL, " Saving...");
    unit.flash_saved = true;
    ui_set_unit(&u, &unit);
    ui_request_done(&u, true, NULL, now);
    row_is(13, UI_ATTR_NORMAL, " Saved in flash");
}

static void test_a_long_press_disarms_save(void) {
    to_flash_row(1);
    event(ROTARY_PRESS);
    event(ROTARY_LONG_PRESS);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    tft_row(11, UI_ATTR_CURSOR, "  Save to flash", UI_MORE_DOWN);
    title_is(" Settings");
}

static void test_clear_with_nothing_saved_says_so(void) {
    to_flash_row(2);
    event(ROTARY_PRESS);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    tft_row(11, UI_ATTR_CURSOR, "  Clear flash", UI_MORE_DOWN);
    row_is(13, UI_ATTR_WARN, " Nothing saved in flash");
}

static void test_clear_is_armed_by_a_press_and_done_by_another(void) {
    unit.flash_saved = true;
    unit.from_flash = true;
    ui_set_unit(&u, &unit);
    to_flash_row(2);
    event(ROTARY_PRESS);
    tft_row(11, UI_ATTR_CURSOR, "  <Clear flash?>", UI_MORE_DOWN);
    event(ROTARY_PRESS);
    take_flash(UI_FLASH_CLEAR);
    row_is(9, UI_ATTR_NORMAL, "  Settings     card"); /* what it will be */
    row_is(13, UI_ATTR_NORMAL, " Clearing...");
    unit.flash_saved = false;
    unit.from_flash = false;
    ui_set_unit(&u, &unit);
    ui_request_done(&u, true, NULL, now);
    row_is(13, UI_ATTR_NORMAL, " Flash cleared");
}

static void test_a_failed_flash_request_says_why(void) {
    to_flash_row(1);
    event(ROTARY_PRESS);
    event(ROTARY_PRESS);
    take_flash(UI_FLASH_SAVE);
    ui_request_done(&u, false, "can't write the flash", now);
    row_is(13, UI_ATTR_WARN, " can't write the flash");
}

static void test_the_flash_rows_are_refused_while_the_card_is_on_usb(void) {
    unit.card = false;
    unit.usb = true;
    ui_set_unit(&u, &unit);
    for (unsigned k = 0; k < 3; k++) {
        if (k) event(ROTARY_LONG_PRESS); /* home again: the press armed nothing */
        to_flash_row(k);
        event(ROTARY_PRESS);
        TEST_ASSERT_FALSE(ui_take_request(&u, &req));
        row_is(13, UI_ATTR_WARN, " The card is on USB");
    }
}

static void test_a_flash_request_while_another_is_under_way_is_refused(void) {
    to_flash_row(1);
    event(ROTARY_PRESS);
    event(ROTARY_PRESS);
    take_flash(UI_FLASH_SAVE);
    event(ROTARY_PRESS);
    event(ROTARY_PRESS);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    row_is(13, UI_ATTR_WARN, " Busy: try again in a moment");
}

static void test_oled_64_flash_rows_fit_and_the_status_line_names_the_flash(void) {
    ui_set_layout(&u, UI_LAYOUT_OLED_64);
    to_flash_row(1);
    oled_row(1, UI_ATTR_NORMAL, "Boot baud  125000", UI_MORE_UP);
    oled_row(2, UI_ATTR_NORMAL, "Settings     card", ' ');
    oled_row(3, UI_ATTR_CURSOR, "Save to flash", UI_MORE_DOWN);
    row_is(4, UI_ATTR_FAINT, "Pico's flash");
    event(ROTARY_PRESS);
    oled_row(3, UI_ATTR_CURSOR, "<Save to flash?>", UI_MORE_DOWN);
    event(ROTARY_CW);
    oled_row(3, UI_ATTR_CURSOR, "<Save to flash?>", UI_MORE_DOWN);
    event(ROTARY_LONG_PRESS);
    event(ROTARY_CW);
    oled_row(1, UI_ATTR_NORMAL, "Settings     card", UI_MORE_UP);
    oled_row(3, UI_ATTR_CURSOR, "Clear flash", UI_MORE_DOWN);
    event(ROTARY_CW);
    oled_row(3, UI_ATTR_CURSOR, "Firmware     none", ' '); /* the last row: nothing below */
    row_is(4, UI_ATTR_FAINT, "Running v" RMFE_VERSION);
}

/* --- Rotate 180: display-type's -rotate, on the OLED and the TFT --------------------------------------------- */

/* The TFT's, after the knob's row: no, then turned to yes and saved as display-type's choice 0 (yes). */
static void test_tft_rotate_180_comes_after_the_knob_and_asks_for_yes(void) {
    unit.config.display = CONFIG_DISPLAY_TFT;
    ui_set_unit(&u, &unit);
    event(ROTARY_LONG_PRESS);
    for (unsigned i = 0; i < 9; i++)
        event(ROTARY_CW);
    row_is(10, UI_ATTR_NORMAL, "  Knob         full");
    tft_row(11, UI_ATTR_CURSOR, "  Rotate 180   no", UI_MORE_DOWN);
    row_is(1, UI_ATTR_FAINT, " RMFE.CFG: display-type");
    event(ROTARY_PRESS);
    tft_row(11, UI_ATTR_CURSOR, "  Rotate 180   <no>", UI_MORE_DOWN);
    event(ROTARY_CCW);
    tft_row(11, UI_ATTR_CURSOR, "  Rotate 180   <yes>", UI_MORE_DOWN);
    event(ROTARY_PRESS);
    take_set(CONFIG_ITEM_ROTATE, 0);
}

/* After the knob's row: no, then turned to yes and saved as display-type's choice 0 (yes). */
static void test_oled_rotate_180_comes_after_the_knob_and_asks_for_yes(void) {
    oled(UI_LAYOUT_OLED_64);
    event(ROTARY_LONG_PRESS);
    for (unsigned i = 0; i < 9; i++)
        event(ROTARY_CW);
    oled_row(1, UI_ATTR_NORMAL, "Show discs     no", UI_MORE_UP);
    oled_row(2, UI_ATTR_NORMAL, "Knob         full", ' ');
    oled_row(3, UI_ATTR_CURSOR, "Rotate 180     no", UI_MORE_DOWN);
    row_is(4, UI_ATTR_FAINT, "display-type");
    event(ROTARY_PRESS);
    oled_row(3, UI_ATTR_CURSOR, "Rotate 180   <no>", UI_MORE_DOWN);
    event(ROTARY_CCW);
    oled_row(3, UI_ATTR_CURSOR, "Rotate 180  <yes>", UI_MORE_DOWN);
    event(ROTARY_PRESS);
    take_set(CONFIG_ITEM_ROTATE, 0);
}

static void test_oled_rotate_180_shows_the_setting_in_force(void) {
    unit.config.display = CONFIG_DISPLAY_OLED_128X64;
    unit.config.display_rotate = true;
    ui_set_unit(&u, &unit);
    oled(UI_LAYOUT_OLED_64);
    event(ROTARY_LONG_PRESS);
    for (unsigned i = 0; i < 9; i++)
        event(ROTARY_CW);
    oled_row(3, UI_ATTR_CURSOR, "Rotate 180    yes", UI_MORE_DOWN);
}

/* A change of layout keeps the cursor on its row, though the rows before it are a different number. */
static void test_a_change_of_layout_keeps_the_settings_cursor_on_its_row(void) {
    to_flash_row(0); /* the TFT's Settings row */
    oled(UI_LAYOUT_OLED_64);
    oled_row(3, UI_ATTR_CURSOR, "Settings     card", UI_MORE_DOWN); /* the 13th row on both */
    oled_row(2, UI_ATTR_NORMAL, "Boot baud  125000", ' ');
    ui_set_layout(&u, UI_LAYOUT_TFT);
    row_is(1, UI_ATTR_FAINT, " From RMFE.CFG, or the Pico's flash");
}

/* ---- the firmware update (pico/fw_update.h) ---- */

/* A version other than the one running, newer or older. */
static const char *other_version(void) {
    return strcmp(RMFE_VERSION, "9.9.9") ? "9.9.9" : "9.9.8";
}

static void to_firmware_row(const char *version, bool slots) {
    unit.fw_slots = slots;
    snprintf(unit.fw_version, sizeof unit.fw_version, "%s", version);
    ui_set_unit(&u, &unit);
    to_flash_row(3);
}

static void test_the_firmware_row_shows_the_cards_update(void) {
    to_firmware_row(other_version(), true);
    char want[UI_COLS + 1];
    snprintf(want, sizeof want, "  Firmware     %s", other_version());
    row_is(11, UI_ATTR_CURSOR, want);
}

static void test_firmware_is_armed_by_a_press_and_installed_by_another(void) {
    to_firmware_row(other_version(), true);
    event(ROTARY_PRESS);
    char want[UI_COLS + 1];
    snprintf(want, sizeof want, "  <Install %s?>", other_version());
    row_is(11, UI_ATTR_CURSOR, want);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    event(ROTARY_CW); /* turning changes nothing */
    row_is(11, UI_ATTR_CURSOR, want);
    event(ROTARY_PRESS);
    TEST_ASSERT_TRUE(ui_take_request(&u, &req));
    TEST_ASSERT_EQUAL(UI_REQ_FIRMWARE, req.kind);
    TEST_ASSERT_EQUAL_STRING(other_version(), req.path); /* what the menu showed, for the platform to check */
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    snprintf(want, sizeof want, " Installing %s...", other_version());
    row_is(13, UI_ATTR_NORMAL, want);
    tick(UI_MESSAGE_MS); /* stays while it is under way */
    row_is(13, UI_ATTR_NORMAL, want);
}

static void test_a_long_press_leaves_the_firmware_row_unarmed(void) {
    to_firmware_row(other_version(), true);
    event(ROTARY_PRESS);
    event(ROTARY_LONG_PRESS);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    char want[UI_COLS + 1];
    snprintf(want, sizeof want, "  Firmware     %s", other_version());
    row_is(11, UI_ATTR_CURSOR, want);
}

static void test_a_failed_install_says_why(void) {
    to_firmware_row(other_version(), true);
    event(ROTARY_PRESS);
    event(ROTARY_PRESS);
    TEST_ASSERT_TRUE(ui_take_request(&u, &req));
    ui_request_done(&u, false, "the file changed", now);
    row_is(13, UI_ATTR_WARN, " Firmware: the file changed");
}

static void test_firmware_is_refused_with_none_on_the_card(void) {
    to_firmware_row("", true);
    event(ROTARY_PRESS);
    row_is(11, UI_ATTR_CURSOR, "  Firmware     none");
    row_is(13, UI_ATTR_WARN, " No firmware on the card");
    event(ROTARY_PRESS);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
}

static void test_firmware_is_refused_without_the_partition_table(void) {
    to_firmware_row(other_version(), false);
    event(ROTARY_PRESS);
    row_is(13, UI_ATTR_WARN, " Needs the partition table");
    event(ROTARY_PRESS);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
}

static void test_the_version_running_is_not_installed_again(void) {
    to_firmware_row(RMFE_VERSION, true);
    event(ROTARY_PRESS);
    row_is(13, UI_ATTR_WARN, " v" RMFE_VERSION " is running already");
    event(ROTARY_PRESS);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
}

static void test_firmware_is_refused_while_the_card_is_on_usb(void) {
    unit.card = false;
    unit.usb = true;
    to_firmware_row(other_version(), true);
    event(ROTARY_PRESS);
    row_is(13, UI_ATTR_WARN, " The card is on USB");
    event(ROTARY_PRESS);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
}

static void test_an_armed_install_is_dropped_if_the_cards_update_changes(void) {
    to_firmware_row(other_version(), true);
    event(ROTARY_PRESS);
    unit.fw_version[0] = '\0'; /* the card taken out */
    ui_set_unit(&u, &unit);
    row_is(11, UI_ATTR_CURSOR, "  Firmware     none");
    event(ROTARY_PRESS); /* arms nothing: says why */
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    row_is(13, UI_ATTR_WARN, " No firmware on the card");
}

static void test_oled_64_the_armed_install_fits(void) {
    ui_set_layout(&u, UI_LAYOUT_OLED_64);
    to_firmware_row("1.15.0", true);
    event(ROTARY_PRESS);
    oled_row(3, UI_ATTR_CURSOR, "<Install 1.15.0?>", ' ');
    event(ROTARY_LONG_PRESS);
    snprintf(unit.fw_version, sizeof unit.fw_version, "1.65.999"); /* too long for the word too */
    ui_set_unit(&u, &unit);
    oled_row(3, UI_ATTR_CURSOR, "Firmware 1.65.999", ' ');
    event(ROTARY_PRESS);
    oled_row(3, UI_ATTR_CURSOR, "<1.65.999?>", ' ');
}

/* --- write-protecting an image ------------------------------------------------------------------------------ */

/* Drive A's list: "(eject)", "(new disc)", games/, a.imd (in A, the cursor on it) and b.imd (protected), which are rows
 * 2 to 6 on the TFT. */
static void open_list_to_protect(void) {
    drive(0, "a.imd", DISK_IMAGE_IMD, 40, false);
    ui_set_unit(&u, &unit);
    show_cursor();
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "");
    dirlist_clear(&list);
    TEST_ASSERT_TRUE(dirlist_add(&list, "b.imd", false, false));
    dirlist_set_protected(&list, 0, true);
    TEST_ASSERT_TRUE(dirlist_add(&list, "a.imd", false, false));
    TEST_ASSERT_TRUE(dirlist_add(&list, "games", true, false));
    ui_request_done(&u, true, NULL, now);
}

static void test_a_protected_image_has_a_padlock_before_its_name(void) {
    open_list_to_protect();
    row_is(4, UI_ATTR_NORMAL, "  games/");
    row_is(5, UI_ATTR_CURSOR, "* a.imd");
    row_is(6, UI_ATTR_NORMAL,
           " \x06"
           "b.imd");
    row_is(14, UI_ATTR_FAINT, " Press: choose. Hold: protect, or back");
    event(ROTARY_CW);
    row_is(14, UI_ATTR_FAINT, " Press: choose. Hold: unprotect, or back");
}

static void test_a_long_press_on_an_image_offers_to_protect_it_and_a_press_does(void) {
    open_list_to_protect();
    event(ROTARY_LONG_PRESS);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req)); /* only offered */
    row_is(5, UI_ATTR_CURSOR, "* <Protect?>");
    row_is(14, UI_ATTR_FAINT, " Press: do it. Turn: cancel. Hold: home");
    event(ROTARY_PRESS);
    take(UI_REQ_PROTECT, 0, "a.imd");
    TEST_ASSERT_EQUAL_UINT(1, req.choice);
    row_is(5, UI_ATTR_CURSOR, "* a.imd"); /* no padlock until it is done */
    row_is(13, UI_ATTR_NORMAL, " Protecting...");
    drive(0, "a.imd", DISK_IMAGE_IMD, 40, true);
    ui_set_unit(&u, &unit);
    ui_request_done(&u, true, NULL, now);
    row_is(5, UI_ATTR_CURSOR,
           "*\x06"
           "a.imd"); /* still in the list */
    row_is(13, UI_ATTR_NORMAL, " Protected");
}

static void test_a_protected_image_is_offered_unprotecting(void) {
    open_list_to_protect();
    event(ROTARY_CW);
    event(ROTARY_LONG_PRESS);
    row_is(6, UI_ATTR_CURSOR, " \x06<Unprotect?>");
    event(ROTARY_PRESS);
    take(UI_REQ_PROTECT, 0, "b.imd");
    TEST_ASSERT_EQUAL_UINT(0, req.choice);
    ui_request_done(&u, true, NULL, now);
    row_is(6, UI_ATTR_CURSOR, "  b.imd");
    row_is(13, UI_ATTR_NORMAL, " Unprotected");
}

static void test_a_second_long_press_goes_home_and_changes_nothing(void) {
    open_list_to_protect();
    event(ROTARY_LONG_PRESS);
    event(ROTARY_LONG_PRESS);
    title_is(" RMFloppyEmulator");
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    event(ROTARY_PRESS); /* the offer isn't still there on coming back */
    take(UI_REQ_LIST, 0, "");
    const char *names[] = {"a.imd"};
    list_done(names, 1);
    row_is(4, UI_ATTR_CURSOR, "* a.imd");
}

static void test_a_turn_drops_the_offer_and_stays_on_the_image(void) {
    open_list_to_protect();
    event(ROTARY_LONG_PRESS);
    event(ROTARY_CW);
    row_is(5, UI_ATTR_CURSOR, "* a.imd");
    event(ROTARY_CW);
    row_is(6, UI_ATTR_CURSOR,
           " \x06"
           "b.imd");
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
}

static void test_a_long_press_on_anything_but_an_image_goes_home_at_once(void) {
    for (unsigned up = 1; up <= 3; up++) { /* games/, (new disc), (eject) */
        setUp();
        open_list_to_protect();
        for (unsigned k = 0; k < up; k++)
            event(ROTARY_CCW);
        row_is(5 - up, UI_ATTR_CURSOR, up == 1 ? "  games/" : up == 2 ? "  (new disc)" : "  (eject)");
        event(ROTARY_LONG_PRESS);
        title_is(" RMFloppyEmulator");
    }
}

static void test_the_offer_goes_with_the_idle_timeout(void) {
    open_list_to_protect();
    event(ROTARY_LONG_PRESS);
    tick(UI_IDLE_MS);
    title_is(" RMFloppyEmulator");
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
}

static void test_a_change_in_the_drives_drops_the_offer(void) {
    open_list_to_protect();
    event(ROTARY_LONG_PRESS);
    drive(0, NULL, DISK_IMAGE_IMD, 0, false); /* "(eject)" goes, so the cursor is on b.imd */
    ui_set_unit(&u, &unit);
    row_is(5, UI_ATTR_CURSOR,
           " \x06"
           "b.imd");
}

static void test_a_failed_protect_says_why_and_adds_no_padlock(void) {
    open_list_to_protect();
    event(ROTARY_LONG_PRESS);
    event(ROTARY_PRESS);
    take(UI_REQ_PROTECT, 0, "a.imd");
    ui_request_done(&u, false, "can't write the card", now);
    row_is(5, UI_ATTR_CURSOR, "* a.imd");
    row_is(13, UI_ATTR_WARN, " can't write the card");
}

static void test_protecting_again_before_the_last_is_done_is_refused(void) {
    open_list_to_protect();
    event(ROTARY_LONG_PRESS);
    event(ROTARY_PRESS);
    take(UI_REQ_PROTECT, 0, "a.imd");
    event(ROTARY_CW);
    event(ROTARY_LONG_PRESS);
    event(ROTARY_PRESS);
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    row_is(13, UI_ATTR_WARN, " Busy: try again in a moment");
}

static void test_unprotecting_says_if_the_setting_still_protects_everything(void) {
    unit.config.write_protect = true;
    open_list_to_protect();
    event(ROTARY_CW);
    event(ROTARY_LONG_PRESS);
    event(ROTARY_PRESS);
    take(UI_REQ_PROTECT, 0, "b.imd");
    ui_request_done(&u, true, NULL, now);
    row_is(6, UI_ATTR_CURSOR, "  b.imd");
    row_is(13, UI_ATTR_WARN, " Unprotected, but Write-prot is on");
}

static void test_an_image_in_a_folder_is_protected_by_its_whole_path(void) {
    drive(0, "games/x.imd", DISK_IMAGE_IMD, 40, false);
    ui_set_unit(&u, &unit);
    show_cursor();
    event(ROTARY_PRESS);
    take(UI_REQ_LIST, 0, "games");
    const char *names[] = {"x.imd"};
    list_done(names, 1);
    event(ROTARY_LONG_PRESS);
    event(ROTARY_PRESS);
    take(UI_REQ_PROTECT, 0, "games/x.imd");
}

static void test_oled_64_protecting_names_the_image_on_the_status_line(void) {
    ui_set_layout(&u, UI_LAYOUT_OLED_64);
    open_list_to_protect();
    event(ROTARY_LONG_PRESS);
    row_is(3, UI_ATTR_CURSOR, "* <Protect?>");
    row_is(4, UI_ATTR_FAINT, "a.imd");
    event(ROTARY_CW);
    event(ROTARY_CW);
    row_is(3, UI_ATTR_CURSOR,
           " \x06"
           "b.imd");
}

static void test_oled_home_has_a_padlock_after_a_protected_drives_dot(void) {
    drive(0, "a.imd", DISK_IMAGE_IMD, 40, true);
    drive(1, "b.imd", DISK_IMAGE_IMD, 40, false);
    ui_set_unit(&u, &unit);
    ui_set_layout(&u, UI_LAYOUT_OLED_64);
    row_is(0, UI_ATTR_NORMAL, "A: \x02 \x06");
    row_is(1, UI_ATTR_NORMAL, " a.imd");
    row_is(2, UI_ATTR_NORMAL, "B: \x02");
    ui_set_layout(&u, UI_LAYOUT_OLED_32);
    row_is(0, UI_ATTR_NORMAL,
           "A\x02\x06"
           "a.imd");
    row_is(1, UI_ATTR_NORMAL, "B\x02 b.imd");
}

/* --- the discs' pictures (core/disc_pic.h) ------------------------------------------------------------------- */

/* The rows of drives A and B, which the pictures are beside. */
#define DISC_ROWS_DIRTY 0x3FCu /* 2 to 9 */

static ui_activity_t act;
static disc_pic_t pic;

/* A: a.imd, 40 cylinders. B: b.imd, 80 cylinders, write-protected. Pictures on. */
static void show_discs(void) {
    memset(&act, 0, sizeof act);
    drive(0, "a.imd", DISK_IMAGE_IMD, 40, false);
    drive(1, "b.imd", DISK_IMAGE_IMD, 80, true);
    unit.config.show_discs = true;
    ui_set_unit(&u, &unit);
}

/* A command for drive d, on a track, now: its light comes on, for UI_LIGHT_HOLD_MS (300 ms). */
static void use_drive(unsigned d, unsigned track, bool writing) {
    act.commands++;
    act.drive_commands[d]++;
    act.drive_writing[d] = writing;
    act.drive_has_track[d] = true;
    act.drive_track[d] = (uint8_t)track;
    ui_set_activity(&u, &act, now);
}

static void test_each_drive_has_a_picture_at_home_and_its_rows_stop_short_of_it(void) {
    show_discs();
    TEST_ASSERT_TRUE(ui_disc(&u, 0, &pic));
    TEST_ASSERT_EQUAL(DISC_PIC_WITH_DISC, pic.kind);
    TEST_ASSERT_EQUAL(DISC_PIC_IDLE, pic.light);
    TEST_ASSERT_FALSE(pic.is_protected);
    TEST_ASSERT_TRUE(ui_disc(&u, 1, &pic));
    TEST_ASSERT_TRUE(pic.is_protected);
    TEST_ASSERT_EQUAL_UINT(40, ui_row_cols(&u, 1));
    TEST_ASSERT_EQUAL_UINT(32, ui_row_cols(&u, 2));
    TEST_ASSERT_EQUAL_UINT(32, ui_row_cols(&u, 9));
    TEST_ASSERT_EQUAL_UINT(40, ui_row_cols(&u, 10));
    row_is(4, UI_ATTR_FAINT, "   IMD, 40 cyl");
    row_is(8, UI_ATTR_FAINT, "   IMD, 80 cyl, write-protected"); /* 31 columns: just fits */
    drive(0, NULL, DISK_IMAGE_IMD, 0, false);
    ui_set_unit(&u, &unit);
    TEST_ASSERT_TRUE(ui_disc(&u, 0, &pic));
    TEST_ASSERT_EQUAL(DISC_PIC_EMPTY, pic.kind);
}

static void test_beside_a_picture_a_long_name_wraps_at_32_columns(void) {
    show_discs(); /* 29 columns a row after "A: ": 60 characters show 29 + 28, then the ellipsis */
    char path[61], want2[33] = "A: ", want3[33] = "   ";
    for (unsigned i = 0; i < 60; i++)
        path[i] = (char)('a' + i % 26u);
    path[60] = '\0';
    drive(0, path, DISK_IMAGE_IMD, 40, false);
    ui_set_unit(&u, &unit);
    memcpy(want2 + 3, path, 29);
    memcpy(want3 + 3, path + 29, 28);
    want3[31] = UI_ELLIPSIS;
    row_is(2, UI_ATTR_NORMAL, want2);
    row_is(3, UI_ATTR_NORMAL, want3);
}

static void test_the_pictures_are_only_at_home_on_a_tft_and_can_be_turned_off(void) {
    show_discs();
    event(ROTARY_LONG_PRESS); /* the settings */
    TEST_ASSERT_FALSE(ui_disc(&u, 0, &pic));
    TEST_ASSERT_EQUAL_UINT(40, ui_row_cols(&u, 2));
    event(ROTARY_LONG_PRESS);
    TEST_ASSERT_TRUE(ui_disc(&u, 0, &pic));
    ui_set_layout(&u, UI_LAYOUT_OLED_64);
    TEST_ASSERT_FALSE(ui_disc(&u, 0, &pic));
    ui_set_layout(&u, UI_LAYOUT_TFT);
    TEST_ASSERT_TRUE(ui_disc(&u, 0, &pic));
    unit.config.show_discs = false;
    ui_set_unit(&u, &unit);
    TEST_ASSERT_FALSE(ui_disc(&u, 0, &pic));
    row_is(4, UI_ATTR_FAINT, "   IMD, 40 cylinders");
}

static void test_the_rows_beside_the_pictures_are_drawn_again_when_they_come_and_go(void) {
    show_discs();
    ui_drawn(&u);
    event(ROTARY_LONG_PRESS);
    TEST_ASSERT_EQUAL_HEX32(DISC_ROWS_DIRTY, u.screen.dirty & DISC_ROWS_DIRTY);
    ui_drawn(&u);
    event(ROTARY_LONG_PRESS);
    TEST_ASSERT_EQUAL_HEX32(DISC_ROWS_DIRTY, u.screen.dirty & DISC_ROWS_DIRTY);
    ui_drawn(&u);
    use_drive(0, 0, false);
    tick(200); /* turning dirties no row: only the light's */
    TEST_ASSERT_EQUAL_HEX32(1u << 5, u.screen.dirty);
}

static void test_a_disc_turns_while_its_drive_is_used_and_a_second_after(void) {
    show_discs();
    tick(1000);
    TEST_ASSERT_TRUE(ui_disc(&u, 0, &pic));
    TEST_ASSERT_EQUAL_UINT(0, pic.angle); /* idle: still */
    use_drive(0, 0, false);
    tick(200); /* 40 ms a step */
    TEST_ASSERT_TRUE(ui_disc(&u, 0, &pic));
    TEST_ASSERT_EQUAL_UINT(5, pic.angle);
    TEST_ASSERT_EQUAL(DISC_PIC_READING, pic.light);
    TEST_ASSERT_TRUE(ui_disc(&u, 1, &pic));
    TEST_ASSERT_EQUAL_UINT(0, pic.angle); /* B's doesn't */
    tick(200);                            /* the light is out, 300 ms after the command, but the disc runs on */
    TEST_ASSERT_TRUE(ui_disc(&u, 0, &pic));
    TEST_ASSERT_EQUAL(DISC_PIC_IDLE, pic.light);
    TEST_ASSERT_EQUAL_UINT(10, pic.angle);
    tick(800); /* 1200 ms since the command: 30 steps, a turn of 24 and 6 */
    TEST_ASSERT_TRUE(ui_disc(&u, 0, &pic));
    TEST_ASSERT_EQUAL_UINT(6, pic.angle);
    tick(100); /* 1300: stopped */
    tick(400);
    TEST_ASSERT_TRUE(ui_disc(&u, 0, &pic));
    TEST_ASSERT_EQUAL_UINT(6, pic.angle);
}

static void test_a_disc_does_not_turn_at_start_up(void) {
    ui_init(&u, &list, 0); /* the clock's zero, where every light's time is too */
    now = 0;
    show_discs();
    tick(500);
    TEST_ASSERT_TRUE(ui_disc(&u, 0, &pic));
    TEST_ASSERT_EQUAL_UINT(0, pic.angle);
}

static void test_the_head_slides_to_the_track(void) {
    show_discs();
    use_drive(0, 39, true); /* the last of 40: the innermost */
    tick(20);
    TEST_ASSERT_TRUE(ui_disc(&u, 0, &pic));
    TEST_ASSERT_EQUAL(DISC_PIC_WRITING, pic.light);
    TEST_ASSERT_EQUAL_UINT(1, pic.head); /* a pixel a tick */
    for (unsigned k = 0; k < 20; k++)
        tick(20);
    TEST_ASSERT_TRUE(ui_disc(&u, 0, &pic));
    TEST_ASSERT_EQUAL_UINT(12, pic.head);
    use_drive(0, 0, false);
    for (unsigned k = 0; k < 20; k++)
        tick(20);
    TEST_ASSERT_TRUE(ui_disc(&u, 0, &pic));
    TEST_ASSERT_EQUAL_UINT(0, pic.head);
    use_drive(1, 40, false); /* halfway over 80 cylinders: 40 x 12 / 79 = 6 */
    for (unsigned k = 0; k < 20; k++)
        tick(20);
    TEST_ASSERT_TRUE(ui_disc(&u, 1, &pic));
    TEST_ASSERT_EQUAL_UINT(6, pic.head);
    use_drive(0, 200, false); /* past the disc's end: no further than the innermost */
    for (unsigned k = 0; k < 20; k++)
        tick(20);
    TEST_ASSERT_TRUE(ui_disc(&u, 0, &pic));
    TEST_ASSERT_EQUAL_UINT(12, pic.head);
}

static void test_while_the_card_is_on_usb_one_pc_is_between_them_lit_by_its_reads_and_writes(void) {
    show_discs();
    drive(0, NULL, DISK_IMAGE_IMD, 0, false); /* lending the card empties the drives */
    drive(1, NULL, DISK_IMAGE_IMD, 0, false);
    unit.card = false;
    unit.usb = true;
    ui_set_unit(&u, &unit);
    for (unsigned d = 0; d < 2; d++) {
        TEST_ASSERT_TRUE(ui_disc(&u, d, &pic));
        TEST_ASSERT_EQUAL(d == 0 ? DISC_PIC_PC_TOP : DISC_PIC_PC_BOTTOM, pic.kind);
        TEST_ASSERT_EQUAL(DISC_PIC_IDLE, pic.light);
    }
    act.usb_reads++;
    ui_set_activity(&u, &act, now);
    TEST_ASSERT_TRUE(ui_disc(&u, 0, &pic));
    TEST_ASSERT_EQUAL(DISC_PIC_READING, pic.light);
    act.usb_writes++;
    ui_set_activity(&u, &act, now);
    TEST_ASSERT_TRUE(ui_disc(&u, 1, &pic));
    TEST_ASSERT_EQUAL(DISC_PIC_WRITING, pic.light);
    tick(UI_LIGHT_HOLD_MS);
    TEST_ASSERT_TRUE(ui_disc(&u, 1, &pic));
    TEST_ASSERT_EQUAL(DISC_PIC_IDLE, pic.light);
    show_discs();
    unit.card = true;
    unit.usb = false; /* back with the unit */
    ui_set_unit(&u, &unit);
    TEST_ASSERT_TRUE(ui_disc(&u, 0, &pic));
    TEST_ASSERT_EQUAL(DISC_PIC_WITH_DISC, pic.kind);
}

/* --- a line on the console (ui_insert) ---------------------------------------------------------------------- */

static void test_a_line_puts_an_image_in_a_drive_from_anywhere_in_the_menu(void) {
    TEST_ASSERT_NULL(ui_insert(&u, "B games/Dragon World.IMD", now));
    row_is(13, UI_ATTR_NORMAL, " B: inserting...");
    take(UI_REQ_INSERT, 1, "games/Dragon World.IMD");
    ui_request_done(&u, true, NULL, now);
    row_is(13, UI_ATTR_NORMAL, " B: Dragon World.IMD");

    show_cursor();
    event(ROTARY_LONG_PRESS);                         /* the settings */
    TEST_ASSERT_NULL(ui_insert(&u, "a /x.imd", now)); /* either case, and a leading / */
    title_is(" RMFloppyEmulator");
    row_is(2, UI_ATTR_NORMAL, "A: (empty)"); /* home, with no cursor */
    take(UI_REQ_INSERT, 0, "x.imd");
}

static void test_a_line_with_only_the_letter_empties_the_drive(void) {
    drive(0, "games/x.imd", DISK_IMAGE_IMD, 40, false);
    ui_set_unit(&u, &unit);
    TEST_ASSERT_NULL(ui_insert(&u, "A", now));
    take(UI_REQ_EJECT, 0, "");
    ui_request_done(&u, true, NULL, now);
    TEST_ASSERT_NULL(ui_insert(&u, "A ", now));
    take(UI_REQ_EJECT, 0, "");
}

static void test_a_line_for_what_is_so_already_asks_for_nothing(void) {
    drive(0, "games/x.imd", DISK_IMAGE_IMD, 40, false);
    ui_set_unit(&u, &unit);
    TEST_ASSERT_NULL(ui_insert(&u, "A GAMES/X.IMD", now)); /* names on a FAT card ignore case */
    TEST_ASSERT_NULL(ui_insert(&u, "B", now));
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
}

static void test_a_line_is_refused_with_the_reason(void) {
    drive(0, "games/x.imd", DISK_IMAGE_IMD, 40, false);
    ui_set_unit(&u, &unit);
    TEST_ASSERT_EQUAL_STRING("no such drive", ui_insert(&u, "", now));
    TEST_ASSERT_EQUAL_STRING("no such drive", ui_insert(&u, "C x.imd", now));
    TEST_ASSERT_EQUAL_STRING("no such drive", ui_insert(&u, "Ax.imd", now));
    TEST_ASSERT_EQUAL_STRING("not a path", ui_insert(&u, "B games//x.imd", now));
    TEST_ASSERT_EQUAL_STRING("not a path", ui_insert(&u, "B games\\x.imd", now));
    TEST_ASSERT_EQUAL_STRING("it is in the other drive", ui_insert(&u, "B games/X.imd", now));
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
    TEST_ASSERT_NULL(ui_insert(&u, "B y.imd", now));
    TEST_ASSERT_EQUAL_STRING("busy", ui_insert(&u, "A z.imd", now)); /* asked for */
    take(UI_REQ_INSERT, 1, "y.imd");
    TEST_ASSERT_EQUAL_STRING("busy", ui_insert(&u, "A z.imd", now)); /* and being done */
    ui_request_done(&u, true, NULL, now);
    unit.card = false;
    ui_set_unit(&u, &unit);
    TEST_ASSERT_EQUAL_STRING("No SD card", ui_insert(&u, "A z.imd", now));
    unit.usb = true;
    ui_set_unit(&u, &unit);
    TEST_ASSERT_EQUAL_STRING("The card is on USB", ui_insert(&u, "A z.imd", now));
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
}

static void test_a_line_takes_the_longest_path_and_refuses_one_longer(void) {
    char text[2u + CONFIG_PATH_MAX + 1u] = "A ";
    memset(text + 2, 'x', CONFIG_PATH_MAX);
    text[2u + CONFIG_PATH_MAX] = '\0';
    TEST_ASSERT_EQUAL_STRING("Path too long", ui_insert(&u, text, now));
    text[2u + CONFIG_PATH_MAX - 1u] = '\0';
    TEST_ASSERT_NULL(ui_insert(&u, text, now));
    take(UI_REQ_INSERT, 0, text + 2);
}

static void test_the_console_lists_a_folder_and_the_menu_stays_home(void) {
    static const char *const names[] = {"b.imd", "a.imd"};
    show_cursor();
    event(ROTARY_PRESS); /* the menu's own list, of the root */
    take(UI_REQ_LIST, 0, "");
    TEST_ASSERT_EQUAL_STRING("busy", ui_list(&u, "games", now)); /* it is being filled */
    list_done(names, 2);
    TEST_ASSERT_NULL(ui_list(&u, "/games/old/", now));
    title_is(" RMFloppyEmulator");
    take(UI_REQ_LIST, 0, "games/old");
    list_done(names, 2);
    title_is(" RMFloppyEmulator");
    TEST_ASSERT_EQUAL_STRING("b.imd", dirlist_name(&list, 0)); /* as the platform left it */
    TEST_ASSERT_NULL(ui_list(&u, "/", now));
    take(UI_REQ_LIST, 0, "");
}

static void test_the_console_lists_no_folder_when_it_cannot(void) {
    char text[CONFIG_PATH_MAX + 1u];
    memset(text, 'x', CONFIG_PATH_MAX);
    text[CONFIG_PATH_MAX] = '\0';
    TEST_ASSERT_EQUAL_STRING("Path too long", ui_list(&u, text, now));
    unit.card = false;
    ui_set_unit(&u, &unit);
    TEST_ASSERT_EQUAL_STRING("No SD card", ui_list(&u, "", now));
    unit.usb = true;
    ui_set_unit(&u, &unit);
    TEST_ASSERT_EQUAL_STRING("The card is on USB", ui_list(&u, "", now));
    TEST_ASSERT_FALSE(ui_take_request(&u, &req));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_home_shows_each_drive_with_its_kind_and_no_cursor_until_the_knob_is_used);
    RUN_TEST(test_home_shows_a_raw_image_as_img);
    RUN_TEST(test_the_first_turn_only_shows_the_cursor_and_it_hides_again_without_the_knob);
    RUN_TEST(test_the_first_press_only_shows_the_cursor);
    RUN_TEST(test_an_empty_drive_says_so);
    RUN_TEST(test_a_long_name_runs_onto_the_next_row_and_ends_in_an_ellipsis_if_still_too_long);
    RUN_TEST(test_no_card_or_no_rom_is_a_warning);
    RUN_TEST(test_turning_at_home_picks_a_drive_and_stops_at_the_ends);
    RUN_TEST(test_only_rows_that_change_are_dirty);
    RUN_TEST(test_press_lists_the_folder_of_the_drives_image);
    RUN_TEST(test_the_list_comes_sorted_with_the_cursor_on_the_drives_image);
    RUN_TEST(test_an_empty_drive_lists_the_root_without_eject_or_up);
    RUN_TEST(test_a_folder_with_no_images_says_so);
    RUN_TEST(test_choosing_an_image_asks_for_it_and_goes_home_to_wait);
    RUN_TEST(test_a_failed_insert_says_why);
    RUN_TEST(test_the_image_in_the_other_drive_is_marked_and_refused);
    RUN_TEST(test_choosing_the_image_already_in_the_drive_just_goes_home);
    RUN_TEST(test_into_a_folder_and_back_up_lands_on_that_folder);
    RUN_TEST(test_an_image_in_a_folder_is_asked_for_by_its_whole_path);
    RUN_TEST(test_eject_asks_to_empty_the_drive);
    RUN_TEST(test_new_disc_shows_its_format_and_turning_steps_through_them);
    RUN_TEST(test_a_second_press_makes_the_disc_in_the_folder_shown_and_goes_home);
    RUN_TEST(test_a_new_disc_that_fails_says_why);
    RUN_TEST(test_a_long_press_leaves_the_format_then_goes_home);
    RUN_TEST(test_the_format_is_forgotten_on_leaving);
    RUN_TEST(test_the_format_starts_at_a_fixed_drive_type);
    RUN_TEST(test_the_format_starts_at_the_images_for_a_drive_that_follows_it);
    RUN_TEST(test_a_folder_that_cannot_be_read_says_so);
    RUN_TEST(test_a_long_press_goes_home);
    RUN_TEST(test_leaving_the_knob_alone_goes_home);
    RUN_TEST(test_a_list_that_comes_after_leaving_is_ignored);
    RUN_TEST(test_choosing_again_before_the_last_request_is_taken_is_refused);
    RUN_TEST(test_the_list_scrolls_to_keep_the_cursor_on_screen);
    RUN_TEST(test_a_long_name_scrolls_once_under_the_cursor_and_ends_in_an_ellipsis_elsewhere);
    RUN_TEST(test_too_many_to_list_is_noted);
    RUN_TEST(test_a_read_lights_the_drive_with_its_track_then_goes_out);
    RUN_TEST(test_a_write_lights_drive_b_and_a_command_without_a_track_says_only_what);
    RUN_TEST(test_the_light_stays_on_while_a_command_is_being_served);
    RUN_TEST(test_commands_are_shown_only_with_show_commands);
    RUN_TEST(test_the_command_row_names_sectors_counts_and_drive_less_commands);
    RUN_TEST(test_a_command_just_started_leaves_the_last_one_shown);
    RUN_TEST(test_oled_64_home_has_each_drive_over_its_name_with_a_dot_and_a_status_line);
    RUN_TEST(test_oled_the_first_turn_shows_the_cursor_and_the_next_moves_it);
    RUN_TEST(test_oled_the_cursor_hides_again_without_the_knob_and_comes_back_where_it_was);
    RUN_TEST(test_oled_the_first_press_only_shows_the_cursor);
    RUN_TEST(test_oled_the_dot_lights_and_the_status_line_says_what_and_where);
    RUN_TEST(test_oled_show_commands_puts_the_last_command_on_the_status_line);
    RUN_TEST(test_oled_no_card_or_rom_is_a_warning_on_the_status_line);
    RUN_TEST(test_oled_a_long_name_scrolls_once_when_the_cursor_comes_to_it_then_stays);
    RUN_TEST(test_oled_64_choosing_has_a_title_three_rows_and_where_on_the_status_line);
    RUN_TEST(test_oled_a_long_name_in_the_list_scrolls_once);
    RUN_TEST(test_oled_a_long_folder_is_cut_from_the_left);
    RUN_TEST(test_oled_a_long_message_scrolls_once_on_the_status_line);
    RUN_TEST(test_oled_too_many_to_list_is_on_the_status_line);
    RUN_TEST(test_oled_coming_home_from_choosing_shows_the_cursor_but_leaving_by_time_does_not);
    RUN_TEST(test_oled_32_home_has_a_row_a_drive_and_a_wide_status_line);
    RUN_TEST(test_oled_32_choosing_has_two_rows_and_the_drive_on_the_status_line);
    RUN_TEST(test_oled_new_disc_fits_its_row);
    RUN_TEST(test_changing_the_layout_redraws_every_row);
    RUN_TEST(test_a_long_press_at_home_opens_the_settings_with_each_value);
    RUN_TEST(test_settings_show_the_values_in_force);
    RUN_TEST(test_the_screen_off_option_steps_through_its_times);
    RUN_TEST(test_turning_picks_an_option_and_names_its_key_and_stops_at_the_ends);
    RUN_TEST(test_press_changes_a_value_with_the_knob_and_press_again_saves_it);
    RUN_TEST(test_each_choice_of_a_list_is_stepped_through);
    RUN_TEST(test_pressing_on_the_value_already_set_saves_nothing);
    RUN_TEST(test_a_long_press_cancels_a_change_and_another_goes_home);
    RUN_TEST(test_a_failed_save_says_why);
    RUN_TEST(test_saving_again_before_the_last_is_done_is_refused);
    RUN_TEST(test_leaving_the_settings_alone_goes_home);
    RUN_TEST(test_while_the_card_is_on_usb_only_usb_storage_changes_and_no_image_can_be_chosen);
    RUN_TEST(test_oled_64_settings_have_a_title_three_rows_and_the_key_on_the_status_line);
    RUN_TEST(test_oled_32_settings_have_two_rows_and_the_key_on_the_status_line);
    RUN_TEST(test_oled_64_splash_shows_name_version_and_copyright_then_home);
    RUN_TEST(test_oled_32_splash_fits_two_rows_and_the_status_line);
    RUN_TEST(test_oled_the_knob_ends_the_splash_and_does_nothing_else);
    RUN_TEST(test_the_tft_has_no_splash);
    RUN_TEST(test_oled_the_card_on_usb_is_a_warning_on_the_status_line);
    RUN_TEST(test_a_pc_read_lights_the_usb_row_then_goes_out);
    RUN_TEST(test_a_pc_write_lights_it_as_writing_and_each_access_keeps_it_lit);
    RUN_TEST(test_the_pc_light_goes_out_when_the_card_comes_back);
    RUN_TEST(test_without_reads_or_writes_the_pc_light_stays_out);
    RUN_TEST(test_oled_the_pc_light_is_on_the_status_line);
    RUN_TEST(test_the_display_goes_dark_a_minute_after_anything_happened);
    RUN_TEST(test_the_knob_in_the_dark_only_lights_it);
    RUN_TEST(test_the_knob_keeps_it_lit_for_another_minute);
    RUN_TEST(test_a_drive_light_lights_it_and_it_goes_dark_a_minute_after);
    RUN_TEST(test_it_stays_lit_while_a_command_is_being_served);
    RUN_TEST(test_it_stays_lit_while_a_request_is_served_and_its_answer_shows);
    RUN_TEST(test_the_pc_light_lights_it);
    RUN_TEST(test_a_change_in_what_the_unit_holds_lights_it_and_the_same_again_does_not);
    RUN_TEST(test_display_off_secs_sets_the_time_and_255_is_never);
    RUN_TEST(test_the_settings_row_says_where_they_come_from_and_switches_to_flash);
    RUN_TEST(test_the_settings_row_switches_back_to_the_card);
    RUN_TEST(test_pressing_on_the_source_already_in_use_asks_nothing);
    RUN_TEST(test_with_the_settings_from_flash_the_options_name_the_flash);
    RUN_TEST(test_save_is_armed_by_a_press_and_done_by_another);
    RUN_TEST(test_a_long_press_disarms_save);
    RUN_TEST(test_clear_with_nothing_saved_says_so);
    RUN_TEST(test_clear_is_armed_by_a_press_and_done_by_another);
    RUN_TEST(test_a_failed_flash_request_says_why);
    RUN_TEST(test_the_flash_rows_are_refused_while_the_card_is_on_usb);
    RUN_TEST(test_a_flash_request_while_another_is_under_way_is_refused);
    RUN_TEST(test_oled_64_flash_rows_fit_and_the_status_line_names_the_flash);
    RUN_TEST(test_tft_rotate_180_comes_after_the_knob_and_asks_for_yes);
    RUN_TEST(test_oled_rotate_180_comes_after_the_knob_and_asks_for_yes);
    RUN_TEST(test_oled_rotate_180_shows_the_setting_in_force);
    RUN_TEST(test_a_change_of_layout_keeps_the_settings_cursor_on_its_row);
    RUN_TEST(test_the_firmware_row_shows_the_cards_update);
    RUN_TEST(test_firmware_is_armed_by_a_press_and_installed_by_another);
    RUN_TEST(test_a_long_press_leaves_the_firmware_row_unarmed);
    RUN_TEST(test_a_failed_install_says_why);
    RUN_TEST(test_firmware_is_refused_with_none_on_the_card);
    RUN_TEST(test_firmware_is_refused_without_the_partition_table);
    RUN_TEST(test_the_version_running_is_not_installed_again);
    RUN_TEST(test_firmware_is_refused_while_the_card_is_on_usb);
    RUN_TEST(test_an_armed_install_is_dropped_if_the_cards_update_changes);
    RUN_TEST(test_oled_64_the_armed_install_fits);
    RUN_TEST(test_a_protected_image_has_a_padlock_before_its_name);
    RUN_TEST(test_a_long_press_on_an_image_offers_to_protect_it_and_a_press_does);
    RUN_TEST(test_a_protected_image_is_offered_unprotecting);
    RUN_TEST(test_a_second_long_press_goes_home_and_changes_nothing);
    RUN_TEST(test_a_turn_drops_the_offer_and_stays_on_the_image);
    RUN_TEST(test_a_long_press_on_anything_but_an_image_goes_home_at_once);
    RUN_TEST(test_the_offer_goes_with_the_idle_timeout);
    RUN_TEST(test_a_change_in_the_drives_drops_the_offer);
    RUN_TEST(test_a_failed_protect_says_why_and_adds_no_padlock);
    RUN_TEST(test_protecting_again_before_the_last_is_done_is_refused);
    RUN_TEST(test_unprotecting_says_if_the_setting_still_protects_everything);
    RUN_TEST(test_an_image_in_a_folder_is_protected_by_its_whole_path);
    RUN_TEST(test_oled_64_protecting_names_the_image_on_the_status_line);
    RUN_TEST(test_oled_home_has_a_padlock_after_a_protected_drives_dot);
    RUN_TEST(test_each_drive_has_a_picture_at_home_and_its_rows_stop_short_of_it);
    RUN_TEST(test_beside_a_picture_a_long_name_wraps_at_32_columns);
    RUN_TEST(test_the_pictures_are_only_at_home_on_a_tft_and_can_be_turned_off);
    RUN_TEST(test_the_rows_beside_the_pictures_are_drawn_again_when_they_come_and_go);
    RUN_TEST(test_a_disc_turns_while_its_drive_is_used_and_a_second_after);
    RUN_TEST(test_a_disc_does_not_turn_at_start_up);
    RUN_TEST(test_the_head_slides_to_the_track);
    RUN_TEST(test_while_the_card_is_on_usb_one_pc_is_between_them_lit_by_its_reads_and_writes);
    RUN_TEST(test_a_line_puts_an_image_in_a_drive_from_anywhere_in_the_menu);
    RUN_TEST(test_a_line_with_only_the_letter_empties_the_drive);
    RUN_TEST(test_a_line_for_what_is_so_already_asks_for_nothing);
    RUN_TEST(test_a_line_is_refused_with_the_reason);
    RUN_TEST(test_a_line_takes_the_longest_path_and_refuses_one_longer);
    RUN_TEST(test_the_console_lists_a_folder_and_the_menu_stays_home);
    RUN_TEST(test_the_console_lists_no_folder_when_it_cannot);
    return UNITY_END();
}
