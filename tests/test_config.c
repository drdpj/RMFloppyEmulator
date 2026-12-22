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
#include "core/config.h"

#include <stdio.h>
#include <string.h>

#include "unity.h"

/* Expected values from the option descriptions in core/config.h and docs/sd-card.md. */

static config_t c;
static unsigned nwarn, warn_line[8];
static const char *warn_why[8];

static void on_warn(void *ctx, unsigned line, const char *why) {
    (void)ctx;
    if (nwarn < 8) {
        warn_line[nwarn] = line;
        warn_why[nwarn] = why;
    }
    nwarn++;
}

static void parse(const char *text) {
    config_parse(&c, text, strlen(text), on_warn, NULL);
}

void setUp(void) {
    config_defaults(&c);
    nwarn = 0;
}
void tearDown(void) {}

/* --- RMFE.CFG ------------------------------------------------------------------------------------- */

static void test_defaults_are_last_image_no_write_protect_auto_drives_and_idc_rom(void) {
    TEST_ASSERT_EQUAL(CONFIG_STARTUP_LAST, c.image_on_startup);
    TEST_ASSERT_FALSE(c.write_protect);
    TEST_ASSERT_EQUAL(IDC_DRIVE_FOLLOW_IMAGE, c.drive_type[0]);
    TEST_ASSERT_EQUAL(IDC_DRIVE_FOLLOW_IMAGE, c.drive_type[1]);
    TEST_ASSERT_EQUAL_STRING("IDC.ROM", c.idc_rom);
}

static void test_an_empty_file_leaves_the_defaults(void) {
    config_parse(&c, NULL, 0, on_warn, NULL);
    parse("");
    TEST_ASSERT_EQUAL(CONFIG_STARTUP_LAST, c.image_on_startup);
    TEST_ASSERT_EQUAL_UINT(0, nwarn);
}

static void test_every_option_is_read(void) {
    parse("image-on-startup = static\n"
          "write-protect = yes\n"
          "drive-a = 80\n"
          "drive-b = 40\n"
          "idc-rom = roms/IDC5-1J.ROM\n");
    TEST_ASSERT_EQUAL_UINT(0, nwarn);
    TEST_ASSERT_EQUAL(CONFIG_STARTUP_STATIC, c.image_on_startup);
    TEST_ASSERT_TRUE(c.write_protect);
    TEST_ASSERT_EQUAL(IDC_DRIVE_80_TRACK, c.drive_type[0]);
    TEST_ASSERT_EQUAL(IDC_DRIVE_40_TRACK, c.drive_type[1]);
    TEST_ASSERT_EQUAL_STRING("roms/IDC5-1J.ROM", c.idc_rom);
}

static void test_each_value_of_each_keyword_option(void) {
    parse("image-on-startup = init\nwrite-protect = no\ndrive-a = auto\n");
    TEST_ASSERT_EQUAL(CONFIG_STARTUP_INIT, c.image_on_startup);
    TEST_ASSERT_FALSE(c.write_protect);
    TEST_ASSERT_EQUAL(IDC_DRIVE_FOLLOW_IMAGE, c.drive_type[0]);
    parse("image-on-startup = last\n");
    TEST_ASSERT_EQUAL(CONFIG_STARTUP_LAST, c.image_on_startup);
    parse("drive-b = 8in\n");
    TEST_ASSERT_EQUAL(IDC_DRIVE_8_INCH, c.drive_type[1]);
    TEST_ASSERT_EQUAL_UINT(0, nwarn);
}

static void test_comments_blank_lines_spaces_case_quotes_and_line_endings(void) {
    parse("# RMFE.CFG\r\n"
          "\r\n"
          "   \t\n"
          "  # indented comment\n"
          "  WRITE-PROTECT=Yes  \r\n"
          "Drive-A\t=\t\"80\"\r"
          "idc-rom = \"My ROMs/IDC 3.ROM\"");
    TEST_ASSERT_EQUAL_UINT(0, nwarn);
    TEST_ASSERT_TRUE(c.write_protect);
    TEST_ASSERT_EQUAL(IDC_DRIVE_80_TRACK, c.drive_type[0]);
    TEST_ASSERT_EQUAL_STRING("My ROMs/IDC 3.ROM", c.idc_rom); /* a path keeps its case and spaces */
}

static void test_the_last_setting_of_an_option_wins(void) {
    parse("drive-b = 40\ndrive-b = 80\n");
    TEST_ASSERT_EQUAL(IDC_DRIVE_80_TRACK, c.drive_type[1]);
}

static void test_unknown_options_and_bad_values_are_reported_by_line_and_ignored(void) {
    parse("nav-mode = indexed\n"      /* FlashFloppy's, not ours */
          "write-protect = maybe\n"   /* bad value: the default stays */
          "drive-a = 120\n"           /* bad value */
          "just some words\n"         /* no = */
          "image-on-startup = init\n" /* still read after all that */
    );
    TEST_ASSERT_EQUAL_UINT(4, nwarn);
    TEST_ASSERT_EQUAL_UINT(1, warn_line[0]);
    TEST_ASSERT_EQUAL_STRING("unknown option", warn_why[0]);
    TEST_ASSERT_EQUAL_UINT(2, warn_line[1]);
    TEST_ASSERT_EQUAL_UINT(3, warn_line[2]);
    TEST_ASSERT_EQUAL_UINT(4, warn_line[3]);
    TEST_ASSERT_FALSE(c.write_protect);
    TEST_ASSERT_EQUAL(IDC_DRIVE_FOLLOW_IMAGE, c.drive_type[0]);
    TEST_ASSERT_EQUAL(CONFIG_STARTUP_INIT, c.image_on_startup);
}

static void test_line_numbers_count_crlf_and_blank_lines_once_each(void) {
    parse("\r\n\r\n\nbad\r\n");
    TEST_ASSERT_EQUAL_UINT(1, nwarn);
    TEST_ASSERT_EQUAL_UINT(4, warn_line[0]);
}

static void test_a_rom_path_too_long_or_empty_is_refused(void) {
    char text[400] = "idc-rom = ";
    memset(text + strlen(text), 'x', CONFIG_PATH_MAX); /* 256 characters: one too many */
    parse(text);
    parse("idc-rom =\n");
    TEST_ASSERT_EQUAL_UINT(2, nwarn);
    TEST_ASSERT_EQUAL_STRING("IDC.ROM", c.idc_rom);
}

static void test_a_rom_path_of_255_characters_fits(void) {
    char text[400] = "idc-rom = ";
    memset(text + strlen(text), 'y', CONFIG_PATH_MAX - 1);
    parse(text);
    TEST_ASSERT_EQUAL_UINT(0, nwarn);
    TEST_ASSERT_EQUAL_size_t(CONFIG_PATH_MAX - 1, strlen(c.idc_rom));
}

static void test_a_line_too_long_is_reported_not_read(void) {
    char text[600] = "drive-a = 80";
    memset(text + strlen(text), ' ', 400); /* trailing spaces would be trimmed, but the line is too long */
    parse(text);
    TEST_ASSERT_EQUAL_UINT(1, nwarn);
    TEST_ASSERT_EQUAL(IDC_DRIVE_FOLLOW_IMAGE, c.drive_type[0]);
}

static void test_without_a_warning_callback_bad_lines_are_still_ignored(void) {
    const char *text = "bogus\ndrive-a = 80\n";
    config_parse(&c, text, strlen(text), NULL, NULL);
    TEST_ASSERT_EQUAL(IDC_DRIVE_80_TRACK, c.drive_type[0]);
}

static void test_text_is_read_only_up_to_its_length(void) {
    const char *text = "drive-a = 80\ndrive-b = 80\n";
    config_parse(&c, text, 13, on_warn, NULL); /* just the first line */
    TEST_ASSERT_EQUAL(IDC_DRIVE_80_TRACK, c.drive_type[0]);
    TEST_ASSERT_EQUAL(IDC_DRIVE_FOLLOW_IMAGE, c.drive_type[1]);
}

static void test_show_commands_is_off_by_default_and_takes_yes_or_no(void) {
    TEST_ASSERT_FALSE(c.show_commands);
    parse("show-commands = yes\n");
    TEST_ASSERT_TRUE(c.show_commands);
    parse("show-commands = maybe\n");
    TEST_ASSERT_TRUE(c.show_commands);
    TEST_ASSERT_EQUAL_UINT(1, nwarn);
    TEST_ASSERT_EQUAL_STRING("show-commands must be yes or no", warn_why[0]);
    parse("Show-Commands = NO\n");
    TEST_ASSERT_FALSE(c.show_commands);
}

static void test_show_discs_is_on_by_default_and_takes_yes_or_no(void) {
    TEST_ASSERT_TRUE(c.show_discs);
    parse("show-discs = no\n");
    TEST_ASSERT_FALSE(c.show_discs);
    parse("show-discs = spinning\n");
    TEST_ASSERT_FALSE(c.show_discs);
    TEST_ASSERT_EQUAL_UINT(1, nwarn);
    TEST_ASSERT_EQUAL_STRING("show-discs must be yes or no", warn_why[0]);
    parse("Show-Discs = YES\n");
    TEST_ASSERT_TRUE(c.show_discs);
}

static void test_fast_baud_is_125000_by_default_and_takes_62500(void) {
    TEST_ASSERT_EQUAL_UINT32(125000u, c.fast_baud);
    parse("fast-baud = 62500\n");
    TEST_ASSERT_EQUAL_UINT32(62500u, c.fast_baud);
    TEST_ASSERT_EQUAL_UINT(0, nwarn);
    parse("Fast-Baud = \"125000\"\n");
    TEST_ASSERT_EQUAL_UINT32(125000u, c.fast_baud);
}

static void test_fast_baud_rejects_other_rates_and_keeps_the_last(void) {
    parse("fast-baud = 62500\nfast-baud = 9600\nfast-baud = 115200\nfast-baud =\n");
    TEST_ASSERT_EQUAL_UINT32(62500u, c.fast_baud);
    TEST_ASSERT_EQUAL_UINT(3, nwarn);
    TEST_ASSERT_EQUAL_STRING("fast-baud must be 125000 or 62500", warn_why[0]);
    TEST_ASSERT_EQUAL_UINT(2, warn_line[0]);
    TEST_ASSERT_EQUAL_UINT(4, warn_line[2]);
}

/* 125000, the IDC's, since the boot block goes paced (core/link.h, link_set_paced). */
static void test_boot_baud_is_125000_by_default_and_takes_62500(void) {
    TEST_ASSERT_EQUAL_UINT32(125000u, c.boot_baud);
    parse("boot-baud = 62500\n");
    TEST_ASSERT_EQUAL_UINT32(62500u, c.boot_baud);
    TEST_ASSERT_EQUAL_UINT(0, nwarn);
    parse("BOOT-BAUD = 125000\n");
    TEST_ASSERT_EQUAL_UINT32(125000u, c.boot_baud);
}

static void test_boot_baud_rejects_other_rates_and_keeps_the_last(void) {
    parse("boot-baud = 62500\nboot-baud = 9600\nboot-baud = fast\n");
    TEST_ASSERT_EQUAL_UINT32(62500u, c.boot_baud);
    TEST_ASSERT_EQUAL_UINT(2, nwarn);
    TEST_ASSERT_EQUAL_STRING("boot-baud must be 62500 or 125000", warn_why[0]);
    TEST_ASSERT_EQUAL_UINT(2, warn_line[0]);
    TEST_ASSERT_EQUAL_UINT(3, warn_line[1]);
}

static void test_display_type_is_auto_by_default(void) {
    TEST_ASSERT_EQUAL(CONFIG_DISPLAY_AUTO, c.display);
    TEST_ASSERT_FALSE(c.display_rotate);
}

static void test_display_type_takes_each_kind_and_an_oled_turned_round(void) {
    parse("display-type = tft\n");
    TEST_ASSERT_EQUAL(CONFIG_DISPLAY_TFT, c.display);
    parse("display-type = oled-128x32\n");
    TEST_ASSERT_EQUAL(CONFIG_DISPLAY_OLED_128X32, c.display);
    TEST_ASSERT_FALSE(c.display_rotate);
    parse("Display-Type = OLED-128x64-Rotate\n");
    TEST_ASSERT_EQUAL(CONFIG_DISPLAY_OLED_128X64, c.display);
    TEST_ASSERT_TRUE(c.display_rotate);
    parse("display-type = auto\n");
    TEST_ASSERT_EQUAL(CONFIG_DISPLAY_AUTO, c.display);
    TEST_ASSERT_FALSE(c.display_rotate);
    TEST_ASSERT_EQUAL_UINT(0, nwarn);
}

/* auto-rotate is ours (FlashFloppy's auto has no suffix): whichever display is found is turned round. */
static void test_display_type_auto_rotate_is_auto_turned_round(void) {
    parse("display-type = auto-rotate\n");
    TEST_ASSERT_EQUAL(CONFIG_DISPLAY_AUTO, c.display);
    TEST_ASSERT_TRUE(c.display_rotate);
    TEST_ASSERT_EQUAL_UINT(0, nwarn);
}

/* tft-rotate is ours too (FlashFloppy has no TFT): the TFT turned round. */
static void test_display_type_tft_rotate_is_the_tft_turned_round(void) {
    parse("display-type = TFT-Rotate\n");
    TEST_ASSERT_EQUAL(CONFIG_DISPLAY_TFT, c.display);
    TEST_ASSERT_TRUE(c.display_rotate);
    TEST_ASSERT_EQUAL_UINT(0, nwarn);
}

/* The menu's Rotate 180 changes only -rotate: the kind stays. */
static void test_rotate_180_keeps_the_display_kind(void) {
    static const struct {
        const char *line;
        const char *yes, *no;
        config_display_t kind;
    } want[] = {
        {"display-type = oled-128x32\n", "oled-128x32-rotate", "oled-128x32", CONFIG_DISPLAY_OLED_128X32},
        {"display-type = oled-128x64-rotate\n", "oled-128x64-rotate", "oled-128x64", CONFIG_DISPLAY_OLED_128X64},
        {"display-type = auto\n", "auto-rotate", "auto", CONFIG_DISPLAY_AUTO},
        {"display-type = tft\n", "tft-rotate", "tft", CONFIG_DISPLAY_TFT},
    };
    for (size_t k = 0; k < sizeof want / sizeof want[0]; k++) {
        parse(want[k].line);
        TEST_ASSERT_EQUAL_STRING(want[k].yes, config_item_value(&c, CONFIG_ITEM_ROTATE, 0));
        TEST_ASSERT_EQUAL_STRING(want[k].no, config_item_value(&c, CONFIG_ITEM_ROTATE, 1));
        config_item_set(&c, CONFIG_ITEM_ROTATE, 0);
        TEST_ASSERT_EQUAL(want[k].kind, c.display);
        TEST_ASSERT_TRUE(c.display_rotate);
        config_item_set(&c, CONFIG_ITEM_ROTATE, 1);
        TEST_ASSERT_EQUAL(want[k].kind, c.display);
        TEST_ASSERT_FALSE(c.display_rotate);
    }
    TEST_ASSERT_EQUAL_UINT(0, nwarn);
}

/* FlashFloppy's LCDs and other suffixes aren't ours, nor is a suffix on its own. */
static void test_display_type_rejects_the_rest_and_keeps_the_last(void) {
    parse("display-type = oled-128x32-rotate\ndisplay-type = lcd-16x02\ndisplay-type = oled-128x64-narrow\n"
          "display-type = -rotate\ndisplay-type = tft-rotate-rotate\n");
    TEST_ASSERT_EQUAL(CONFIG_DISPLAY_OLED_128X32, c.display);
    TEST_ASSERT_TRUE(c.display_rotate);
    TEST_ASSERT_EQUAL_UINT(4, nwarn);
    TEST_ASSERT_EQUAL_STRING("display-type must be auto, tft, oled-128x64 or oled-128x32, optionally with -rotate",
                             warn_why[0]);
    TEST_ASSERT_EQUAL_UINT(2, warn_line[0]);
    TEST_ASSERT_EQUAL_UINT(5, warn_line[3]);
}

static void test_rotary_is_full_and_forward_by_default(void) {
    TEST_ASSERT_EQUAL(CONFIG_ROTARY_FULL, c.rotary);
    TEST_ASSERT_FALSE(c.rotary_reverse);
}

static void test_rotary_takes_each_kind_with_or_without_reverse(void) {
    parse("rotary = half\n");
    TEST_ASSERT_EQUAL(CONFIG_ROTARY_HALF, c.rotary);
    TEST_ASSERT_FALSE(c.rotary_reverse);
    parse("rotary = quarter,reverse\n");
    TEST_ASSERT_EQUAL(CONFIG_ROTARY_QUARTER, c.rotary);
    TEST_ASSERT_TRUE(c.rotary_reverse);
    parse("ROTARY = Full , Reverse\n");
    TEST_ASSERT_EQUAL(CONFIG_ROTARY_FULL, c.rotary);
    TEST_ASSERT_TRUE(c.rotary_reverse);
    parse("rotary = full\n"); /* a later line without reverse turns it off again */
    TEST_ASSERT_FALSE(c.rotary_reverse);
    TEST_ASSERT_EQUAL_UINT(0, nwarn);
}

static void test_rotary_refuses_other_kinds_and_suffixes_and_keeps_its_setting(void) {
    parse("rotary = half,reverse\n"
          "rotary = gray\n"
          "rotary = full,backwards\n"
          "rotary = ,reverse\n"
          "rotary =\n");
    TEST_ASSERT_EQUAL_UINT(4, nwarn);
    for (unsigned i = 0; i < 4; i++)
        TEST_ASSERT_EQUAL_UINT(i + 2, warn_line[i]);
    TEST_ASSERT_EQUAL_STRING("rotary must be full, half or quarter, optionally with ,reverse", warn_why[0]);
    TEST_ASSERT_EQUAL(CONFIG_ROTARY_HALF, c.rotary);
    TEST_ASSERT_TRUE(c.rotary_reverse);
}

/* --- IMAGE_x.CFG / INIT_x.CFG -------------------------------------------------------------------------- */

static void test_the_image_path_is_the_first_real_line_trimmed(void) {
    char path[CONFIG_PATH_MAX];
    const char *text = "# chosen on the display\r\n\r\n  games/Dragon World.IMD  \r\nignored.imd\r\n";
    TEST_ASSERT_TRUE(config_image_path(text, strlen(text), path, sizeof path));
    TEST_ASSERT_EQUAL_STRING("games/Dragon World.IMD", path);
}

static void test_an_image_path_may_be_quoted_and_needs_no_line_ending(void) {
    char path[CONFIG_PATH_MAX];
    const char *text = "\"SYSTEM.IMD\"";
    TEST_ASSERT_TRUE(config_image_path(text, strlen(text), path, sizeof path));
    TEST_ASSERT_EQUAL_STRING("SYSTEM.IMD", path);
}

static void test_no_image_path_in_an_empty_or_comment_only_file(void) {
    char path[CONFIG_PATH_MAX];
    TEST_ASSERT_FALSE(config_image_path("", 0, path, sizeof path));
    TEST_ASSERT_FALSE(config_image_path(NULL, 0, path, sizeof path));
    TEST_ASSERT_FALSE(config_image_path("# none\n\n", 8, path, sizeof path));
    TEST_ASSERT_FALSE(config_image_path("\"\"\n", 3, path, sizeof path));
}

static void test_an_image_path_that_does_not_fit_is_refused(void) {
    char path[8];
    TEST_ASSERT_FALSE(config_image_path("ABCDEFGH", 8, path, sizeof path)); /* 8 + NUL > 8 */
    TEST_ASSERT_TRUE(config_image_path("ABCDEFG", 7, path, sizeof path));
    TEST_ASSERT_EQUAL_STRING("ABCDEFG", path);
}

/* --- the listing -------------------------------------------------------------------------------------- */

static void test_listed_images_are_imd_and_hfe_not_dot_names_or_hidden(void) {
    TEST_ASSERT_TRUE(config_is_listed_image("SYSTEM.IMD", false));
    TEST_ASSERT_TRUE(config_is_listed_image("dragon.hfe", false));
    TEST_ASSERT_FALSE(config_is_listed_image("SYSTEM.IMD", true));    /* hidden */
    TEST_ASSERT_FALSE(config_is_listed_image("._SYSTEM.IMD", false)); /* macOS's resource forks */
    TEST_ASSERT_FALSE(config_is_listed_image(".hidden.hfe", false));
    TEST_ASSERT_FALSE(config_is_listed_image("IDC.ROM", false));
    TEST_ASSERT_FALSE(config_is_listed_image("RMFE.CFG", false));
}

static void test_names_sort_ignoring_case_then_by_bytes(void) {
    TEST_ASSERT_TRUE(config_compare_names("apple.imd", "Banana.imd") < 0);
    TEST_ASSERT_TRUE(config_compare_names("Banana.imd", "apple.imd") > 0);
    TEST_ASSERT_TRUE(config_compare_names("a.imd", "ab.imd") < 0); /* '.' sorts before 'b' */
    TEST_ASSERT_TRUE(config_compare_names("ab", "a") > 0);
    TEST_ASSERT_TRUE(config_compare_names("A.IMD", "a.imd") < 0); /* only case differs: 'A' < 'a' */
    TEST_ASSERT_EQUAL_INT(0, config_compare_names("same.imd", "same.imd"));
    TEST_ASSERT_TRUE(config_same_path("games/A.IMD", "Games/a.imd")); /* one file on a FAT card */
    TEST_ASSERT_FALSE(config_same_path("a.imd", "a.im"));
    TEST_ASSERT_FALSE(config_same_path("a.im", "a.imd"));
    TEST_ASSERT_FALSE(config_same_path("a.imd", "b.imd"));
}

/* --- usb-storage, and the settings menu's options ---------------------------------------------------------- */

static void test_usb_storage_is_off_by_default_and_takes_yes_or_no(void) {
    TEST_ASSERT_FALSE(c.usb_storage);
    parse("usb-storage = yes\n");
    TEST_ASSERT_TRUE(c.usb_storage);
    parse("usb-storage = maybe\n");
    TEST_ASSERT_TRUE(c.usb_storage);
    TEST_ASSERT_EQUAL_UINT(1, nwarn);
    parse("USB-Storage = NO\n");
    TEST_ASSERT_FALSE(c.usb_storage);
}

static void test_usb_serial_is_on_by_default_and_takes_yes_or_no(void) {
    TEST_ASSERT_TRUE(c.usb_serial);
    parse("usb-serial = no\n");
    TEST_ASSERT_FALSE(c.usb_serial);
    parse("usb-serial = sometimes\n");
    TEST_ASSERT_FALSE(c.usb_serial);
    TEST_ASSERT_EQUAL_UINT(1, nwarn);
    parse("USB-Serial = YES\n");
    TEST_ASSERT_TRUE(c.usb_serial);
}

/* The menu's options and their values, by hand from docs/sd-card.md's table. */
static void test_the_menus_options_are_the_list_options_with_their_values_in_the_files_words(void) {
    static const struct {
        config_item_t item;
        const char *key;
        unsigned n;
        const char *values[6];
    } want[] = {
        {CONFIG_ITEM_USB_STORAGE, "usb-storage", 2, {"yes", "no"}},
        {CONFIG_ITEM_WRITE_PROTECT, "write-protect", 2, {"yes", "no"}},
        {CONFIG_ITEM_IMAGE_ON_STARTUP, "image-on-startup", 3, {"last", "static", "init"}},
        {CONFIG_ITEM_DRIVE_A, "drive-a", 4, {"auto", "40", "80", "8in"}},
        {CONFIG_ITEM_DRIVE_B, "drive-b", 4, {"auto", "40", "80", "8in"}},
        {CONFIG_ITEM_DISPLAY_OFF, "display-off-secs", 6, {"10", "30", "60", "120", "240", "255"}},
        {CONFIG_ITEM_SHOW_COMMANDS, "show-commands", 2, {"yes", "no"}},
        {CONFIG_ITEM_SHOW_DISCS, "show-discs", 2, {"yes", "no"}},
        {CONFIG_ITEM_ROTARY,
         "rotary",
         6,
         {"full", "half", "quarter", "full,reverse", "half,reverse", "quarter,reverse"}},
        {CONFIG_ITEM_ROTATE, "display-type", 2, {"auto-rotate", "auto"}}, /* with the default display, auto */
        {CONFIG_ITEM_FAST_BAUD, "fast-baud", 2, {"125000", "62500"}},
        {CONFIG_ITEM_BOOT_BAUD, "boot-baud", 2, {"125000", "62500"}},
    };
    config_t d;
    config_defaults(&d);
    TEST_ASSERT_EQUAL_UINT(CONFIG_ITEM_COUNT, sizeof want / sizeof want[0]);
    for (unsigned i = 0; i < CONFIG_ITEM_COUNT; i++) {
        TEST_ASSERT_EQUAL(i, want[i].item);
        TEST_ASSERT_EQUAL_STRING(want[i].key, config_item_key(want[i].item));
        TEST_ASSERT_EQUAL_UINT(want[i].n, config_item_choices(want[i].item));
        for (unsigned k = 0; k < want[i].n; k++)
            TEST_ASSERT_EQUAL_STRING(want[i].values[k], config_item_value(&d, want[i].item, k));
    }
}

/* Each choice, set, is what the same "key = value" line in RMFE.CFG gives, and reads back as itself. */
static void test_each_choice_sets_what_its_line_would_and_reads_back(void) {
    for (unsigned i = 0; i < CONFIG_ITEM_COUNT; i++) {
        config_item_t item = (config_item_t)i;
        for (unsigned k = 0; k < config_item_choices(item); k++) {
            config_t by_line, by_menu;
            char line[64];
            config_defaults(&by_line);
            snprintf(line, sizeof line, "%s = %s\n", config_item_key(item), config_item_value(&by_line, item, k));
            config_parse(&by_line, line, strlen(line), on_warn, NULL);
            config_defaults(&by_menu);
            config_item_set(&by_menu, item, k);
            TEST_ASSERT_EQUAL_MESSAGE(0, memcmp(&by_line, &by_menu, sizeof by_line), line);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(k, config_item_get(&by_menu, item), line);
        }
    }
    TEST_ASSERT_EQUAL_UINT(0, nwarn);
}

static void test_the_defaults_read_as_the_first_choice_but_auto_drives_and_no_usb_or_commands(void) {
    TEST_ASSERT_EQUAL_UINT(1, config_item_get(&c, CONFIG_ITEM_USB_STORAGE));   /* no */
    TEST_ASSERT_EQUAL_UINT(1, config_item_get(&c, CONFIG_ITEM_WRITE_PROTECT)); /* no */
    TEST_ASSERT_EQUAL_UINT(0, config_item_get(&c, CONFIG_ITEM_DRIVE_A));       /* auto */
    TEST_ASSERT_EQUAL_UINT(0, config_item_get(&c, CONFIG_ITEM_IMAGE_ON_STARTUP));
    TEST_ASSERT_EQUAL_UINT(1, config_item_get(&c, CONFIG_ITEM_SHOW_COMMANDS));
    TEST_ASSERT_EQUAL_UINT(2, config_item_get(&c, CONFIG_ITEM_DISPLAY_OFF)); /* 60: a minute */
    TEST_ASSERT_EQUAL_UINT(0, config_item_get(&c, CONFIG_ITEM_FAST_BAUD));
    TEST_ASSERT_EQUAL_UINT(0, config_item_get(&c, CONFIG_ITEM_ROTARY));
    parse("rotary = quarter,reverse\n");
    TEST_ASSERT_EQUAL_UINT(5, config_item_get(&c, CONFIG_ITEM_ROTARY));
}

static void test_settings_no_choice_could_make_read_as_none(void) {
    c.fast_baud = 9600;
    TEST_ASSERT_EQUAL_UINT(2, config_item_get(&c, CONFIG_ITEM_FAST_BAUD));
}

/* The OLED's row is 18 characters: the label, a space, and the value in angle brackets while it changes. */
static void test_every_label_and_value_fits_an_oled_row(void) {
    for (unsigned i = 0; i < CONFIG_ITEM_COUNT; i++) {
        config_item_t item = (config_item_t)i;
        size_t label = strlen(config_item_label(item));
        TEST_ASSERT_LESS_OR_EQUAL_size_t(CONFIG_ITEM_LABEL_MAX, label);
        for (unsigned k = 0; k < config_item_choices(item); k++) {
            size_t v = strlen(config_item_choice_label(item, k));
            TEST_ASSERT_LESS_OR_EQUAL_size_t(CONFIG_ITEM_CHOICE_MAX, v);
            TEST_ASSERT_LESS_OR_EQUAL_size_t(18u, label + 1u + v + 2u);
        }
    }
}

/* --- rewriting RMFE.CFG ---------------------------------------------------------------------------------- */

static char out[512];
static size_t out_len;

static void set_line(const char *text, const char *key, const char *value, const char *want) {
    TEST_ASSERT_TRUE(config_set_line(text, strlen(text), key, value, out, sizeof out, &out_len));
    TEST_ASSERT_EQUAL_size_t(strlen(want), out_len);
    TEST_ASSERT_EQUAL_MEMORY(want, out, out_len);
}

static void test_a_setting_replaces_its_line_and_keeps_everything_else(void) {
    set_line("# my settings\n"
             "write-protect = yes\n"
             "\n"
             "drive-a = 80   \n"
             "nonsense\n"
             "#drive-a = 40\n",
             "drive-a", "auto",
             "# my settings\n"
             "write-protect = yes\n"
             "\n"
             "drive-a = auto\n"
             "nonsense\n"
             "#drive-a = 40\n");
}

static void test_a_key_in_any_case_and_spacing_is_found_and_every_line_of_it_set(void) {
    set_line("  DRIVE-A=40\r\nfast-baud = 62500\r\nDrive-A = \"80\"\r\n", "drive-a", "auto",
             "drive-a = auto\r\nfast-baud = 62500\r\ndrive-a = auto\r\n");
}

static void test_a_missing_setting_is_added_with_the_files_line_ending(void) {
    set_line("write-protect = yes\r\n", "usb-storage", "yes", "write-protect = yes\r\nusb-storage = yes\r\n");
    set_line("write-protect = yes", "usb-storage", "yes", "write-protect = yes\nusb-storage = yes\n");
    set_line("a = b\rc = d", "rotary", "half", "a = b\rc = d\rrotary = half\r");
}

static void test_an_empty_file_gets_just_the_setting(void) {
    set_line("", "usb-storage", "no", "usb-storage = no\n");
    TEST_ASSERT_TRUE(config_set_line(NULL, 0, "usb-storage", "no", out, sizeof out, &out_len));
    TEST_ASSERT_EQUAL_size_t(17, out_len);
}

static void test_the_last_line_keeps_having_no_ending_when_it_is_the_one_set(void) {
    set_line("drive-a = 80", "drive-a", "40", "drive-a = 40");
}

static void test_a_result_too_big_is_refused(void) {
    const char *text = "drive-a = 80\n";
    TEST_ASSERT_FALSE(config_set_line(text, strlen(text), "drive-a", "auto", out, 14, &out_len));
    TEST_ASSERT_TRUE(config_set_line(text, strlen(text), "drive-a", "auto", out, 15, &out_len));
    TEST_ASSERT_FALSE(config_set_line(text, strlen(text), "usb-storage", "yes", out, 30, &out_len));
    TEST_ASSERT_TRUE(config_set_line(text, strlen(text), "usb-storage", "yes", out, 31, &out_len));
}

static void test_the_rewritten_file_reads_as_the_setting_with_no_new_warnings(void) {
    const char *text = "# RMFE.CFG\nrotary = half\nshow-commands = yes\n";
    TEST_ASSERT_TRUE(config_set_line(text, strlen(text), "rotary", "quarter,reverse", out, sizeof out, &out_len));
    config_parse(&c, out, out_len, on_warn, NULL);
    TEST_ASSERT_EQUAL(CONFIG_ROTARY_QUARTER, c.rotary);
    TEST_ASSERT_TRUE(c.rotary_reverse);
    TEST_ASSERT_TRUE(c.show_commands);
    TEST_ASSERT_EQUAL_UINT(0, nwarn);
}

/* FlashFloppy's display-off-secs: 0-255 seconds, 255 never, 60 by default. */
static void test_display_off_secs_is_60_by_default_and_takes_0_to_255(void) {
    TEST_ASSERT_EQUAL_UINT(60, c.display_off_secs);
    parse("display-off-secs = 0\n");
    TEST_ASSERT_EQUAL_UINT(0, c.display_off_secs);
    parse("display-off-secs = 255\n");
    TEST_ASSERT_EQUAL_UINT(255, c.display_off_secs);
    parse("Display-Off-Secs = \"45\"\n");
    TEST_ASSERT_EQUAL_UINT(45, c.display_off_secs);
    TEST_ASSERT_EQUAL_UINT(0, nwarn);
    TEST_ASSERT_EQUAL_UINT(6, config_item_get(&c, CONFIG_ITEM_DISPLAY_OFF)); /* not one of the menu's: none */
}

static void test_display_off_secs_out_of_range_or_not_a_number_is_ignored(void) {
    static const char *const bad[] = {"256", "1000", "-1", "", "ten", "6 0", "+5"};
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        char line[64];
        snprintf(line, sizeof line, "display-off-secs = %s\n", bad[i]);
        config_defaults(&c);
        nwarn = 0;
        parse(line);
        TEST_ASSERT_EQUAL_UINT_MESSAGE(1, nwarn, line);
        TEST_ASSERT_EQUAL_UINT_MESSAGE(60, c.display_off_secs, line);
    }
}

/* --- the unit's options as text (config_format_unit, config_parse_part) ------------------------------------ */

/* Every option away from its default, so a line left out of the text shows. */
static void set_all_off_default(config_t *x) {
    config_defaults(x);
    x->image_on_startup = CONFIG_STARTUP_STATIC;
    x->write_protect = true;
    x->drive_type[0] = IDC_DRIVE_40_TRACK;
    x->drive_type[1] = IDC_DRIVE_80_TRACK;
    x->rotary = CONFIG_ROTARY_QUARTER;
    x->rotary_reverse = true;
    x->show_commands = true;
    x->show_discs = false;
    x->fast_baud = LINK_BAUD_HALF;
    x->boot_baud = LINK_BAUD_HALF;
    x->display = CONFIG_DISPLAY_OLED_128X32;
    x->display_rotate = true;
    x->usb_storage = true;
    x->usb_serial = false;
    x->display_off_secs = 7;
}

static void test_the_unit_options_read_back_as_themselves_with_no_warnings(void) {
    config_t want;
    set_all_off_default(&want);
    strcpy(want.idc_rom, "ROMS/OTHER.ROM");
    char text[1024];
    size_t len = 0;
    TEST_ASSERT_TRUE(config_format_unit(&want, text, sizeof text, &len));
    config_parse(&c, text, len, on_warn, NULL);
    TEST_ASSERT_EQUAL_UINT(0, nwarn);
    memset(want.idc_rom, 0, sizeof want.idc_rom);
    strcpy(want.idc_rom, "IDC.ROM"); /* the card's: not in the text, so c keeps the default */
    TEST_ASSERT_EQUAL_MEMORY(&want, &c, sizeof want);
}

static void test_the_unit_options_text_is_one_line_each_without_idc_rom(void) {
    char text[1024];
    size_t len = 0;
    TEST_ASSERT_TRUE(config_format_unit(&c, text, sizeof text, &len));
    text[len] = '\0';
    TEST_ASSERT_EQUAL_STRING("image-on-startup = last\n"
                             "write-protect = no\n"
                             "drive-a = auto\n"
                             "drive-b = auto\n"
                             "rotary = full\n"
                             "show-commands = no\n"
                             "show-discs = yes\n"
                             "fast-baud = 125000\n"
                             "boot-baud = 125000\n"
                             "display-type = auto\n"
                             "usb-storage = no\n"
                             "usb-serial = yes\n"
                             "display-off-secs = 60\n",
                             text);
}

static void test_each_display_off_secs_reads_back(void) {
    for (unsigned secs = 0; secs <= 255u; secs++) {
        config_t want;
        config_defaults(&want);
        want.display_off_secs = (uint8_t)secs;
        char text[1024];
        size_t len = 0;
        TEST_ASSERT_TRUE(config_format_unit(&want, text, sizeof text, &len));
        config_defaults(&c);
        config_parse(&c, text, len, on_warn, NULL);
        TEST_ASSERT_EQUAL_UINT(secs, c.display_off_secs);
    }
    TEST_ASSERT_EQUAL_UINT(0, nwarn);
}

static void test_the_unit_options_text_that_does_not_fit_is_refused(void) {
    char text[1024];
    size_t len = 0, need = 0;
    TEST_ASSERT_TRUE(config_format_unit(&c, text, sizeof text, &need));
    TEST_ASSERT_FALSE(config_format_unit(&c, text, need - 1u, &len));
    TEST_ASSERT_TRUE(config_format_unit(&c, text, need, &len));
    TEST_ASSERT_EQUAL_UINT(need, len);
}

static void test_a_parse_of_the_card_part_takes_only_idc_rom_without_warnings(void) {
    config_parse_part(&c, "fast-baud = 62500\nidc-rom = A.ROM\nnonsense = 1\n", 47, CONFIG_PART_CARD, on_warn, NULL);
    TEST_ASSERT_EQUAL_STRING("A.ROM", c.idc_rom);
    TEST_ASSERT_EQUAL_UINT32(LINK_BAUD_FAST, c.fast_baud);
    TEST_ASSERT_EQUAL_UINT(0, nwarn);
}

static void test_a_parse_of_the_unit_part_leaves_idc_rom_and_warns_of_the_unknown(void) {
    const char *text = "fast-baud = 62500\nidc-rom = A.ROM\nnonsense = 1\n";
    config_parse_part(&c, text, strlen(text), CONFIG_PART_UNIT, on_warn, NULL);
    TEST_ASSERT_EQUAL_STRING("IDC.ROM", c.idc_rom);
    TEST_ASSERT_EQUAL_UINT32(LINK_BAUD_HALF, c.fast_baud);
    TEST_ASSERT_EQUAL_UINT(1, nwarn);
    TEST_ASSERT_EQUAL_UINT(3, warn_line[0]);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_defaults_are_last_image_no_write_protect_auto_drives_and_idc_rom);
    RUN_TEST(test_an_empty_file_leaves_the_defaults);
    RUN_TEST(test_every_option_is_read);
    RUN_TEST(test_each_value_of_each_keyword_option);
    RUN_TEST(test_comments_blank_lines_spaces_case_quotes_and_line_endings);
    RUN_TEST(test_the_last_setting_of_an_option_wins);
    RUN_TEST(test_unknown_options_and_bad_values_are_reported_by_line_and_ignored);
    RUN_TEST(test_line_numbers_count_crlf_and_blank_lines_once_each);
    RUN_TEST(test_a_rom_path_too_long_or_empty_is_refused);
    RUN_TEST(test_a_rom_path_of_255_characters_fits);
    RUN_TEST(test_a_line_too_long_is_reported_not_read);
    RUN_TEST(test_without_a_warning_callback_bad_lines_are_still_ignored);
    RUN_TEST(test_text_is_read_only_up_to_its_length);
    RUN_TEST(test_show_commands_is_off_by_default_and_takes_yes_or_no);
    RUN_TEST(test_show_discs_is_on_by_default_and_takes_yes_or_no);
    RUN_TEST(test_fast_baud_is_125000_by_default_and_takes_62500);
    RUN_TEST(test_fast_baud_rejects_other_rates_and_keeps_the_last);
    RUN_TEST(test_boot_baud_is_125000_by_default_and_takes_62500);
    RUN_TEST(test_boot_baud_rejects_other_rates_and_keeps_the_last);
    RUN_TEST(test_display_type_is_auto_by_default);
    RUN_TEST(test_display_type_takes_each_kind_and_an_oled_turned_round);
    RUN_TEST(test_display_type_auto_rotate_is_auto_turned_round);
    RUN_TEST(test_display_type_tft_rotate_is_the_tft_turned_round);
    RUN_TEST(test_rotate_180_keeps_the_display_kind);
    RUN_TEST(test_display_type_rejects_the_rest_and_keeps_the_last);
    RUN_TEST(test_rotary_is_full_and_forward_by_default);
    RUN_TEST(test_rotary_takes_each_kind_with_or_without_reverse);
    RUN_TEST(test_rotary_refuses_other_kinds_and_suffixes_and_keeps_its_setting);
    RUN_TEST(test_the_image_path_is_the_first_real_line_trimmed);
    RUN_TEST(test_an_image_path_may_be_quoted_and_needs_no_line_ending);
    RUN_TEST(test_no_image_path_in_an_empty_or_comment_only_file);
    RUN_TEST(test_an_image_path_that_does_not_fit_is_refused);
    RUN_TEST(test_listed_images_are_imd_and_hfe_not_dot_names_or_hidden);
    RUN_TEST(test_names_sort_ignoring_case_then_by_bytes);
    RUN_TEST(test_usb_storage_is_off_by_default_and_takes_yes_or_no);
    RUN_TEST(test_usb_serial_is_on_by_default_and_takes_yes_or_no);
    RUN_TEST(test_the_menus_options_are_the_list_options_with_their_values_in_the_files_words);
    RUN_TEST(test_each_choice_sets_what_its_line_would_and_reads_back);
    RUN_TEST(test_the_defaults_read_as_the_first_choice_but_auto_drives_and_no_usb_or_commands);
    RUN_TEST(test_settings_no_choice_could_make_read_as_none);
    RUN_TEST(test_every_label_and_value_fits_an_oled_row);
    RUN_TEST(test_a_setting_replaces_its_line_and_keeps_everything_else);
    RUN_TEST(test_a_key_in_any_case_and_spacing_is_found_and_every_line_of_it_set);
    RUN_TEST(test_a_missing_setting_is_added_with_the_files_line_ending);
    RUN_TEST(test_an_empty_file_gets_just_the_setting);
    RUN_TEST(test_the_last_line_keeps_having_no_ending_when_it_is_the_one_set);
    RUN_TEST(test_a_result_too_big_is_refused);
    RUN_TEST(test_the_rewritten_file_reads_as_the_setting_with_no_new_warnings);
    RUN_TEST(test_display_off_secs_is_60_by_default_and_takes_0_to_255);
    RUN_TEST(test_display_off_secs_out_of_range_or_not_a_number_is_ignored);
    RUN_TEST(test_the_unit_options_read_back_as_themselves_with_no_warnings);
    RUN_TEST(test_the_unit_options_text_is_one_line_each_without_idc_rom);
    RUN_TEST(test_each_display_off_secs_reads_back);
    RUN_TEST(test_the_unit_options_text_that_does_not_fit_is_refused);
    RUN_TEST(test_a_parse_of_the_card_part_takes_only_idc_rom_without_warnings);
    RUN_TEST(test_a_parse_of_the_unit_part_leaves_idc_rom_and_warns_of_the_unknown);
    return UNITY_END();
}
