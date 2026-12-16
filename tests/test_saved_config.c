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

/* Tests of core/saved_config.c: the record of the unit's settings kept in the Pico's flash, and where the settings
 * in force come from. Expected values from core/saved_config.h. */
#include "core/saved_config.h"

#include <string.h>

#include "unity.h"

static config_t c, want;
static uint8_t rec[SAVED_CONFIG_MAX];
static size_t rec_len;
static unsigned nwarn;

static void on_warn(void *ctx, unsigned line, const char *why) {
    (void)ctx;
    (void)line;
    (void)why;
    nwarn++;
}

void setUp(void) {
    config_defaults(&c);
    config_defaults(&want);
    memset(rec, 0xFF, sizeof rec); /* erased flash */
    rec_len = 0;
    nwarn = 0;
}
void tearDown(void) {}

static void save(const config_t *x, bool in_use) {
    TEST_ASSERT_TRUE(saved_config_encode(x, in_use, rec, sizeof rec, &rec_len));
}

/* --- the record ---------------------------------------------------------------------------------------------- */

static void test_erased_flash_has_no_record(void) {
    bool in_use = true;
    TEST_ASSERT_FALSE(saved_config_decode(rec, sizeof rec, &c, &in_use, on_warn, NULL));
    TEST_ASSERT_TRUE(in_use); /* untouched */
    TEST_ASSERT_EQUAL_MEMORY(&want, &c, sizeof c);
}

static void test_a_record_reads_back_with_its_settings_and_flag(void) {
    want.fast_baud = LINK_BAUD_HALF;
    want.rotary = CONFIG_ROTARY_HALF;
    want.write_protect = true;
    save(&want, true);
    bool in_use = false;
    TEST_ASSERT_TRUE(saved_config_decode(rec, sizeof rec, &c, &in_use, on_warn, NULL));
    TEST_ASSERT_TRUE(in_use);
    TEST_ASSERT_EQUAL_MEMORY(&want, &c, sizeof c);
    TEST_ASSERT_EQUAL_UINT(0, nwarn);
    save(&want, false);
    TEST_ASSERT_TRUE(saved_config_decode(rec, sizeof rec, &c, &in_use, on_warn, NULL));
    TEST_ASSERT_FALSE(in_use);
}

static void test_the_record_starts_with_its_magic_format_and_flag_and_holds_the_text(void) {
    save(&want, true);
    TEST_ASSERT_EQUAL_MEMORY("RMFS", rec, 4);
    TEST_ASSERT_EQUAL_HEX8(1, rec[4]);
    TEST_ASSERT_EQUAL_HEX8(1, rec[5]);
    size_t text_len = (size_t)rec[6] | (size_t)rec[7] << 8;
    TEST_ASSERT_EQUAL_UINT(rec_len, SAVED_CONFIG_HEADER + text_len);
    TEST_ASSERT_EQUAL_MEMORY("image-on-startup = last\n", rec + SAVED_CONFIG_HEADER, 24);
}

static void test_the_idc_rom_is_not_kept(void) {
    strcpy(want.idc_rom, "ELSEWHERE.ROM");
    save(&want, true);
    bool in_use;
    TEST_ASSERT_TRUE(saved_config_decode(rec, rec_len, &c, &in_use, on_warn, NULL));
    TEST_ASSERT_EQUAL_STRING("IDC.ROM", c.idc_rom);
}

static void test_a_record_with_any_byte_changed_is_none(void) {
    want.show_commands = true;
    save(&want, true);
    for (size_t i = 0; i < rec_len; i++) {
        uint8_t keep = rec[i];
        rec[i] ^= 0x10u;
        bool in_use = false;
        config_defaults(&c);
        TEST_ASSERT_FALSE_MESSAGE(saved_config_decode(rec, sizeof rec, &c, &in_use, on_warn, NULL), "a byte changed");
        TEST_ASSERT_FALSE(c.show_commands);
        rec[i] = keep;
    }
}

static void test_a_record_cut_short_is_none(void) {
    save(&want, true);
    bool in_use;
    TEST_ASSERT_FALSE(saved_config_decode(rec, rec_len - 1u, &c, &in_use, on_warn, NULL));
    TEST_ASSERT_FALSE(saved_config_decode(rec, SAVED_CONFIG_HEADER - 1u, &c, &in_use, on_warn, NULL));
    TEST_ASSERT_TRUE(saved_config_decode(rec, rec_len, &c, &in_use, on_warn, NULL));
}

static void test_a_record_that_does_not_fit_is_refused(void) {
    size_t len = 0;
    TEST_ASSERT_FALSE(saved_config_encode(&want, true, rec, SAVED_CONFIG_HEADER + 10u, &len));
    TEST_ASSERT_FALSE(saved_config_encode(&want, true, rec, SAVED_CONFIG_HEADER - 1u, &len));
}

static void test_every_unit_option_fits_with_room_over(void) {
    save(&want, true);
    TEST_ASSERT_LESS_THAN_UINT(SAVED_CONFIG_MAX / 2u, rec_len);
}

/* A record made by hand, with zlib's crc32 of the format, flags, length and text (worked out with Python's
 * zlib.crc32), so a PC tool can make or check one. */
static size_t hand_record(uint8_t *r, uint8_t flags, const char *text, uint32_t crc) {
    size_t n = strlen(text);
    memcpy(r, "RMFS", 4);
    r[4] = 1;
    r[5] = flags;
    r[6] = (uint8_t)n;
    r[7] = (uint8_t)(n >> 8);
    r[8] = (uint8_t)crc;
    r[9] = (uint8_t)(crc >> 8);
    r[10] = (uint8_t)(crc >> 16);
    r[11] = (uint8_t)(crc >> 24);
    memcpy(r + SAVED_CONFIG_HEADER, text, n);
    return SAVED_CONFIG_HEADER + n;
}

static void test_the_crc_is_zlibs_crc32_of_the_header_after_the_magic_and_the_text(void) {
    /* zlib.crc32(bytes([1, 1, 9, 0]) + b"123456789"); the text isn't settings, so it is one line ignored */
    size_t n = hand_record(rec, 1, "123456789", 0x1FF7C065u);
    bool in_use = false;
    TEST_ASSERT_TRUE(saved_config_decode(rec, n, &c, &in_use, on_warn, NULL));
    TEST_ASSERT_TRUE(in_use);
    TEST_ASSERT_EQUAL_UINT(1, nwarn);
    rec[8] ^= 1u;
    TEST_ASSERT_FALSE(saved_config_decode(rec, n, &c, &in_use, on_warn, NULL));
}

static void test_a_later_firmwares_unknown_option_is_ignored_and_the_rest_read(void) {
    size_t n = hand_record(rec, 0, "fast-baud = 62500\nsome-new-option = 3\n", 0x7474B5E9u);
    bool in_use = true;
    TEST_ASSERT_TRUE(saved_config_decode(rec, n, &c, &in_use, on_warn, NULL));
    TEST_ASSERT_FALSE(in_use);
    TEST_ASSERT_EQUAL_UINT32(LINK_BAUD_HALF, c.fast_baud);
    TEST_ASSERT_EQUAL_UINT(1, nwarn);
}

/* --- where the settings come from (saved_config_load) ------------------------------------------------------------ */

static const char card_cfg[] = "fast-baud = 62500\nshow-commands = yes\nidc-rom = CARD.ROM\n";

static bool load(const char *cfg, bool *saved) {
    return saved_config_load(&c, rec, sizeof rec, cfg, cfg ? strlen(cfg) : 0u, saved, on_warn, on_warn, NULL);
}

static void test_with_nothing_saved_the_settings_are_the_cards(void) {
    bool saved = true;
    c.write_protect = true; /* anything there before is replaced */
    TEST_ASSERT_FALSE(load(card_cfg, &saved));
    TEST_ASSERT_FALSE(saved);
    TEST_ASSERT_FALSE(c.write_protect);
    TEST_ASSERT_EQUAL_UINT32(LINK_BAUD_HALF, c.fast_baud);
    TEST_ASSERT_TRUE(c.show_commands);
    TEST_ASSERT_EQUAL_STRING("CARD.ROM", c.idc_rom);
}

static void test_with_nothing_saved_and_no_card_the_settings_are_the_defaults(void) {
    bool saved = true;
    c.write_protect = true;
    TEST_ASSERT_FALSE(load(NULL, &saved));
    TEST_ASSERT_FALSE(saved);
    TEST_ASSERT_EQUAL_MEMORY(&want, &c, sizeof c);
}

static void test_saved_but_not_in_use_the_settings_are_the_cards_alone(void) {
    config_t x;
    config_defaults(&x);
    x.write_protect = true;
    x.rotary_reverse = true;
    save(&x, false);
    bool saved = false;
    TEST_ASSERT_FALSE(load(card_cfg, &saved));
    TEST_ASSERT_TRUE(saved);
    TEST_ASSERT_FALSE(c.write_protect); /* not the saved ones underneath */
    TEST_ASSERT_FALSE(c.rotary_reverse);
    TEST_ASSERT_EQUAL_UINT32(LINK_BAUD_HALF, c.fast_baud);
}

static void test_in_use_the_settings_are_the_flashs_with_the_cards_idc_rom(void) {
    config_t x;
    config_defaults(&x);
    x.write_protect = true;
    x.rotary_reverse = true;
    save(&x, true);
    bool saved = false;
    TEST_ASSERT_TRUE(load(card_cfg, &saved));
    TEST_ASSERT_TRUE(saved);
    TEST_ASSERT_TRUE(c.write_protect);
    TEST_ASSERT_TRUE(c.rotary_reverse);
    TEST_ASSERT_EQUAL_UINT32(LINK_BAUD_FAST, c.fast_baud); /* RMFE.CFG's 62500 isn't taken */
    TEST_ASSERT_FALSE(c.show_commands);
    TEST_ASSERT_EQUAL_STRING("CARD.ROM", c.idc_rom);
    TEST_ASSERT_EQUAL_UINT(0, nwarn); /* the card's other options are skipped, not warned of */
}

static void test_in_use_with_no_card_the_settings_are_the_flashs(void) {
    config_t x;
    config_defaults(&x);
    x.display = CONFIG_DISPLAY_OLED_128X64;
    x.display_rotate = true;
    save(&x, true);
    bool saved = false;
    TEST_ASSERT_TRUE(load(NULL, &saved));
    TEST_ASSERT_EQUAL_MEMORY(&x, &c, sizeof c);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_erased_flash_has_no_record);
    RUN_TEST(test_a_record_reads_back_with_its_settings_and_flag);
    RUN_TEST(test_the_record_starts_with_its_magic_format_and_flag_and_holds_the_text);
    RUN_TEST(test_the_idc_rom_is_not_kept);
    RUN_TEST(test_a_record_with_any_byte_changed_is_none);
    RUN_TEST(test_a_record_cut_short_is_none);
    RUN_TEST(test_a_record_that_does_not_fit_is_refused);
    RUN_TEST(test_every_unit_option_fits_with_room_over);
    RUN_TEST(test_the_crc_is_zlibs_crc32_of_the_header_after_the_magic_and_the_text);
    RUN_TEST(test_a_later_firmwares_unknown_option_is_ignored_and_the_rest_read);
    RUN_TEST(test_with_nothing_saved_the_settings_are_the_cards);
    RUN_TEST(test_with_nothing_saved_and_no_card_the_settings_are_the_defaults);
    RUN_TEST(test_saved_but_not_in_use_the_settings_are_the_cards_alone);
    RUN_TEST(test_in_use_the_settings_are_the_flashs_with_the_cards_idc_rom);
    RUN_TEST(test_in_use_with_no_card_the_settings_are_the_flashs);
    return UNITY_END();
}
