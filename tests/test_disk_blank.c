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
#include "core/disk_imd.h"

#include <string.h>

#include "unity.h"

/*
 * Expected bytes written out by hand from the ImageDisk 1.18 track record (core/disk_imd.h) and RM's formats
 * (docs/protocol.md; docs/sd-card.md, "Raw images"). The sizes are by hand too: a header of 31 + 29 + 1 bytes; an
 * FM cylinder side 0 5 + 16 + 32 = 53, side 1 53 + 16 = 69, so 122; an MFM cylinder 5 + 9 + 18 = 32 and 41, so 73.
 * tests/check_blank.py checks the same discs against tools/imd/make_blank.py.
 */

static uint8_t file[8192];
static uint32_t flen;
static disk_track_t t;

void setUp(void) {
    flen = 0;
}
void tearDown(void) {}

static bool mem_read(void *ctx, uint32_t off, void *buf, uint32_t len) {
    (void)ctx;
    if (off > flen || len > flen - off) return false;
    memcpy(buf, file + off, len);
    return true;
}

static bool mem_write(void *ctx, uint32_t off, const void *buf, uint32_t len) {
    (void)ctx;
    if (off > flen || len > flen - off) return false;
    memcpy(file + off, buf, len);
    return true;
}

/* The whole disc into file[], as the platform writes it: the header, then each cylinder. */
static void make(disk_blank_format_t f) {
    size_t len = 0;
    TEST_ASSERT_EQUAL(DISK_OK, disk_blank_header(file, sizeof file, &len));
    flen = (uint32_t)len;
    for (unsigned c = 0; c < disk_blank_cylinders(f); c++) {
        TEST_ASSERT_EQUAL(DISK_OK, disk_blank_cylinder(f, c, file + flen, sizeof file - flen, &len));
        TEST_ASSERT_LESS_OR_EQUAL_size_t(DISK_BLANK_CYLINDER_MAX, len);
        flen += (uint32_t)len;
    }
}

static void test_formats_have_their_cylinders_and_labels(void) {
    TEST_ASSERT_EQUAL_UINT(40, disk_blank_cylinders(DISK_BLANK_SD));
    TEST_ASSERT_EQUAL_UINT(40, disk_blank_cylinders(DISK_BLANK_DD));
    TEST_ASSERT_EQUAL_UINT(80, disk_blank_cylinders(DISK_BLANK_QD));
    TEST_ASSERT_EQUAL_STRING("SD 40", disk_blank_label(DISK_BLANK_SD));
    TEST_ASSERT_EQUAL_STRING("DD 40", disk_blank_label(DISK_BLANK_DD));
    TEST_ASSERT_EQUAL_STRING("QD 80", disk_blank_label(DISK_BLANK_QD));
}

static void test_header_is_an_imd_header_ending_in_1a(void) {
    static const char want[] = "IMD 1.18: 01/01/2026 00:00:00\r\nRMFloppyEmulator blank disc\r\n\x1a";
    uint8_t buf[DISK_BLANK_HEADER_MAX];
    size_t len = 0;
    TEST_ASSERT_EQUAL(DISK_OK, disk_blank_header(buf, sizeof buf, &len));
    TEST_ASSERT_EQUAL_size_t(61, len);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, buf, 61);
}

static void test_header_that_does_not_fit_is_refused(void) {
    uint8_t buf[60];
    size_t len = 99;
    TEST_ASSERT_EQUAL(DISK_ERR_FULL, disk_blank_header(buf, sizeof buf, &len));
    TEST_ASSERT_EQUAL_size_t(99, len);
}

static void test_mfm_cylinder_is_9_x_512_with_a_head_map_of_0_on_side_1(void) {
    static const uint8_t want[73] = {
        0x05, 0x07, 0x00, 0x09, 0x02,                                                       /* side 0 */
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09,                               /* IDs */
        0x02, 0xE5, 0x02, 0xE5, 0x02, 0xE5, 0x02, 0xE5, 0x02, 0xE5, 0x02, 0xE5, 0x02, 0xE5, /* fills */
        0x02, 0xE5, 0x02, 0xE5,                                                             /* */
        0x05, 0x07, 0x41, 0x09, 0x02,                                                       /* side 1 */
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09,                               /* IDs */
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,                               /* heads */
        0x02, 0xE5, 0x02, 0xE5, 0x02, 0xE5, 0x02, 0xE5, 0x02, 0xE5, 0x02, 0xE5, 0x02, 0xE5, /* fills */
        0x02, 0xE5, 0x02, 0xE5,
    };
    uint8_t buf[DISK_BLANK_CYLINDER_MAX];
    size_t len = 0;
    TEST_ASSERT_EQUAL(DISK_OK, disk_blank_cylinder(DISK_BLANK_DD, 7, buf, sizeof buf, &len));
    TEST_ASSERT_EQUAL_size_t(sizeof want, len);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, buf, sizeof want);
}

static void test_cylinder_0_is_fm_16_x_128_in_every_format(void) {
    static const uint8_t side0_head[5] = {0x02, 0x00, 0x00, 0x10, 0x00};
    static const uint8_t side1_head[5] = {0x02, 0x00, 0x41, 0x10, 0x00};
    static const disk_blank_format_t formats[] = {DISK_BLANK_SD, DISK_BLANK_DD, DISK_BLANK_QD};
    for (unsigned k = 0; k < 3; k++) {
        uint8_t buf[DISK_BLANK_CYLINDER_MAX];
        size_t len = 0;
        TEST_ASSERT_EQUAL(DISK_OK, disk_blank_cylinder(formats[k], 0, buf, sizeof buf, &len));
        TEST_ASSERT_EQUAL_size_t(122, len);
        TEST_ASSERT_EQUAL_HEX8_ARRAY(side0_head, buf, 5);
        TEST_ASSERT_EQUAL_HEX8(0x01, buf[5]);
        TEST_ASSERT_EQUAL_HEX8(0x10, buf[20]);
        TEST_ASSERT_EQUAL_HEX8(0x02, buf[21]); /* the first sector's record */
        TEST_ASSERT_EQUAL_HEX8(0xE5, buf[52]); /* the last's fill */
        TEST_ASSERT_EQUAL_HEX8_ARRAY(side1_head, buf + 53, 5);
        TEST_ASSERT_EQUAL_HEX8(0x10, buf[53 + 20]); /* the last ID */
        TEST_ASSERT_EQUAL_HEX8(0x00, buf[53 + 21]); /* the head map */
        TEST_ASSERT_EQUAL_HEX8(0x00, buf[53 + 36]);
        TEST_ASSERT_EQUAL_HEX8(0x02, buf[53 + 37]);
        TEST_ASSERT_EQUAL_HEX8(0xE5, buf[121]);
    }
}

static void test_single_density_is_fm_on_every_cylinder(void) {
    uint8_t buf[DISK_BLANK_CYLINDER_MAX];
    size_t len = 0;
    TEST_ASSERT_EQUAL(DISK_OK, disk_blank_cylinder(DISK_BLANK_SD, 39, buf, sizeof buf, &len));
    TEST_ASSERT_EQUAL_size_t(122, len);
    const uint8_t head[5] = {0x02, 39, 0x00, 0x10, 0x00};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(head, buf, 5);
}

static void test_cylinder_past_the_last_is_refused(void) {
    uint8_t buf[DISK_BLANK_CYLINDER_MAX];
    size_t len = 0;
    TEST_ASSERT_EQUAL(DISK_ERR_RANGE, disk_blank_cylinder(DISK_BLANK_DD, 40, buf, sizeof buf, &len));
    TEST_ASSERT_EQUAL(DISK_ERR_RANGE, disk_blank_cylinder(DISK_BLANK_SD, 40, buf, sizeof buf, &len));
    TEST_ASSERT_EQUAL(DISK_OK, disk_blank_cylinder(DISK_BLANK_QD, 79, buf, sizeof buf, &len));
    TEST_ASSERT_EQUAL(DISK_ERR_RANGE, disk_blank_cylinder(DISK_BLANK_QD, 80, buf, sizeof buf, &len));
}

static void test_cylinder_that_does_not_fit_is_refused(void) {
    uint8_t buf[DISK_BLANK_CYLINDER_MAX];
    size_t len = 99;
    TEST_ASSERT_EQUAL(DISK_ERR_FULL, disk_blank_cylinder(DISK_BLANK_DD, 0, buf, 121, &len));
    TEST_ASSERT_EQUAL(DISK_ERR_FULL, disk_blank_cylinder(DISK_BLANK_DD, 1, buf, 72, &len));
    TEST_ASSERT_EQUAL(DISK_ERR_FULL, disk_blank_cylinder(DISK_BLANK_DD, 1, buf, 31, &len)); /* not even side 0 */
    TEST_ASSERT_EQUAL_size_t(99, len);
    TEST_ASSERT_EQUAL(DISK_OK, disk_blank_cylinder(DISK_BLANK_DD, 1, buf, 73, &len));
}

static void test_whole_discs_are_the_sizes_worked_out_by_hand(void) {
    make(DISK_BLANK_SD);
    TEST_ASSERT_EQUAL_UINT32(61 + 40 * 122, flen);
    make(DISK_BLANK_DD);
    TEST_ASSERT_EQUAL_UINT32(61 + 122 + 39 * 73, flen);
    make(DISK_BLANK_QD);
    TEST_ASSERT_EQUAL_UINT32(61 + 122 + 79 * 73, flen);
}

/* Each track read back by the IMD reader: as RM's FORMAT leaves a disc, every sector E5. */
static void reads_back(disk_blank_format_t f, unsigned cylinders, bool sd) {
    make(f);
    static disk_imd_t img;
    TEST_ASSERT_EQUAL(DISK_OK, disk_imd_open(&img, mem_read, NULL, flen));
    TEST_ASSERT_EQUAL_UINT(cylinders, img.cylinders);
    TEST_ASSERT_EQUAL_UINT(2, img.sides);
    for (unsigned c = 0; c < cylinders; c++) {
        for (unsigned s = 0; s < 2; s++) {
            TEST_ASSERT_EQUAL(DISK_OK, disk_imd_load(&img, c, s, &t));
            bool fm = c == 0 || sd;
            TEST_ASSERT_EQUAL(fm, t.fm);
            TEST_ASSERT_EQUAL_UINT(fm ? 16 : 9, t.count);
            for (unsigned i = 0; i < t.count; i++) {
                const disk_sector_t *sec = &t.secs[i];
                TEST_ASSERT_EQUAL_UINT(c, sec->c);
                TEST_ASSERT_EQUAL_UINT(0, sec->h);
                TEST_ASSERT_EQUAL_UINT(i + 1, sec->r);
                TEST_ASSERT_EQUAL_UINT(fm ? 128 : 512, sec->size);
                TEST_ASSERT_EQUAL_UINT8(0, sec->flags);
                TEST_ASSERT_EACH_EQUAL_HEX8(0xE5, t.data + sec->data_off, sec->size);
            }
        }
    }
}

static void test_single_density_reads_back_as_40_fm_cylinders(void) {
    reads_back(DISK_BLANK_SD, 40, true);
}

static void test_double_density_reads_back_as_rms_format(void) {
    reads_back(DISK_BLANK_DD, 40, false);
}

static void test_quad_density_reads_back_as_rms_format(void) {
    reads_back(DISK_BLANK_QD, 80, false);
}

/* A track as the IDC's 0C lays it down (core/idc_disk.c; docs/protocol.md): IDs 1.., H 0, E5 in every sector. */
static void formatted(uint8_t cyl, uint8_t side, bool fm) {
    unsigned n = fm ? 16u : 9u;
    uint16_t size = fm ? 128u : 512u;
    disk_track_clear(&t, cyl, side);
    t.fm = fm;
    t.rate_kbps = fm ? 125u : 250u;
    for (unsigned i = 0; i < n; i++) {
        disk_sector_t s = {.c = cyl,
                           .h = 0,
                           .r = (uint8_t)(i + 1u),
                           .n = fm ? 0u : 2u,
                           .size = size,
                           .pos = disk_rm_format_pos(fm, i)};
        TEST_ASSERT_EQUAL(DISK_OK, disk_track_add(&t, &s, NULL));
        memset(t.data + t.secs[i].data_off, 0xE5, size);
    }
}

/* Formatting it on the unit goes in place, every track: no rewrite of the whole image (docs/sd-card.md). */
static void formats_in_place(disk_blank_format_t f, bool sd) {
    make(f);
    static disk_imd_t img;
    TEST_ASSERT_EQUAL(DISK_OK, disk_imd_open(&img, mem_read, NULL, flen));
    for (unsigned c = 0; c < disk_blank_cylinders(f); c++) {
        for (uint8_t s = 0; s < 2; s++) {
            formatted((uint8_t)c, s, c == 0 || sd);
            TEST_ASSERT_EQUAL(DISK_OK, disk_imd_update(&img, mem_write, NULL, &t));
        }
    }
}

static void test_formatting_single_density_goes_in_place(void) {
    formats_in_place(DISK_BLANK_SD, true);
}

static void test_formatting_quad_density_goes_in_place(void) {
    formats_in_place(DISK_BLANK_QD, false);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_formats_have_their_cylinders_and_labels);
    RUN_TEST(test_header_is_an_imd_header_ending_in_1a);
    RUN_TEST(test_header_that_does_not_fit_is_refused);
    RUN_TEST(test_mfm_cylinder_is_9_x_512_with_a_head_map_of_0_on_side_1);
    RUN_TEST(test_cylinder_0_is_fm_16_x_128_in_every_format);
    RUN_TEST(test_single_density_is_fm_on_every_cylinder);
    RUN_TEST(test_cylinder_past_the_last_is_refused);
    RUN_TEST(test_cylinder_that_does_not_fit_is_refused);
    RUN_TEST(test_whole_discs_are_the_sizes_worked_out_by_hand);
    RUN_TEST(test_single_density_reads_back_as_40_fm_cylinders);
    RUN_TEST(test_double_density_reads_back_as_rms_format);
    RUN_TEST(test_quad_density_reads_back_as_rms_format);
    RUN_TEST(test_formatting_single_density_goes_in_place);
    RUN_TEST(test_formatting_quad_density_goes_in_place);
    return UNITY_END();
}
