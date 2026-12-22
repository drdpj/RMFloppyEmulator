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

#include "core/disc_pic.h"

#include <string.h>

#include "unity.h"

/* Expected pixels worked out by hand from the picture as disc_pic.h describes it: 64 x 64, the sleeve the 56 x 56 in
 * the middle (4 to 59), the disc's centre between pixels 31 and 32, its radius 25, the hub's 8 and its hole's 5. */

static disc_pic_t p;
static uint8_t px[DISC_PIC_SIZE][DISC_PIC_SIZE];

void setUp(void) {
    p = (disc_pic_t){.kind = DISC_PIC_WITH_DISC, .light = DISC_PIC_IDLE};
}
void tearDown(void) {}

static void render(void) {
    memset(px, 0xFF, sizeof px);
    for (unsigned y = 0; y < DISC_PIC_SIZE; y++)
        disc_pic_row(&p, y, px[y]);
}

static unsigned count(disc_pic_colour_t c) {
    unsigned n = 0;
    for (unsigned y = 0; y < DISC_PIC_SIZE; y++) {
        for (unsigned x = 0; x < DISC_PIC_SIZE; x++)
            n += px[y][x] == c;
    }
    return n;
}

static void test_every_pixel_is_a_colour_at_every_angle_and_head(void) {
    for (unsigned a = 0; a < DISC_PIC_ANGLES; a++) {
        p.angle = (uint8_t)a;
        p.head = (uint8_t)(a % (DISC_PIC_HEAD_MAX + 1u));
        render();
        for (unsigned y = 0; y < DISC_PIC_SIZE; y++) {
            for (unsigned x = 0; x < DISC_PIC_SIZE; x++)
                TEST_ASSERT_LESS_THAN_UINT(DISC_PIC_COLOURS, px[y][x]);
        }
    }
}

static void test_a_disc_is_in_its_sleeve_inside_a_margin(void) {
    render();
    TEST_ASSERT_EQUAL(DISC_PIC_BACK, px[3][30]);
    TEST_ASSERT_EQUAL(DISC_PIC_EDGE, px[4][30]);
    TEST_ASSERT_EQUAL(DISC_PIC_EDGE, px[30][59]);
    TEST_ASSERT_EQUAL(DISC_PIC_BACK, px[30][60]);
    TEST_ASSERT_EQUAL(DISC_PIC_SLEEVE, px[6][6]);
    TEST_ASSERT_EQUAL(DISC_PIC_DISC, px[12][31]); /* 20 above the centre */
    TEST_ASSERT_EQUAL(DISC_PIC_HUB, px[25][31]);  /* 7 */
    TEST_ASSERT_EQUAL(DISC_PIC_HOLE, px[31][31]);
}

static void test_the_index_hole_goes_round_clockwise(void) {
    /* 12 from the centre: right, down, left, up, a quarter turn (6 steps) each. Down is under the head slot. */
    static const unsigned at[4][2] = {{31, 43}, {43, 31}, {31, 19}, {19, 31}}; /* y, x */
    for (unsigned q = 0; q < 4; q++) {
        p.angle = (uint8_t)(q * 6u);
        render();
        for (unsigned k = 0; k < 4; k++) {
            uint8_t want = k == 1               ? DISC_PIC_SLOT
                           : k == q             ? DISC_PIC_HOLE
                           : k == (q + 2u) % 4u ? DISC_PIC_SHEEN
                                                : DISC_PIC_DISC;
            TEST_ASSERT_EQUAL_UINT8(want, px[at[k][0]][at[k][1]]);
        }
    }
}

static void test_the_head_moves_up_the_slot_from_track_0_inwards(void) {
    render();
    TEST_ASSERT_EQUAL(DISC_PIC_HEAD, px[54][31]); /* three rows high, about row 55 */
    TEST_ASSERT_EQUAL(DISC_PIC_HEAD, px[56][31]);
    TEST_ASSERT_EQUAL(DISC_PIC_SLOT, px[53][31]);
    p.head = DISC_PIC_HEAD_MAX;
    render();
    TEST_ASSERT_EQUAL(DISC_PIC_HEAD, px[43][31]);
    TEST_ASSERT_EQUAL(DISC_PIC_SLOT, px[45][31]);
    TEST_ASSERT_EQUAL_UINT(18, count(DISC_PIC_HEAD)); /* 6 x 3, none of it cut off */
}

static void test_the_notch_is_covered_on_a_protected_disc(void) {
    render();
    TEST_ASSERT_EQUAL(DISC_PIC_BACK, px[15][57]);
    TEST_ASSERT_EQUAL_UINT(0, count(DISC_PIC_TAB));
    p.is_protected = true;
    render();
    TEST_ASSERT_EQUAL(DISC_PIC_TAB, px[15][57]);
    TEST_ASSERT_EQUAL_UINT(5 * 7, count(DISC_PIC_TAB));
}

static void test_an_empty_drive_is_an_outline_with_a_slot(void) {
    p.kind = DISC_PIC_EMPTY;
    render();
    TEST_ASSERT_EQUAL(DISC_PIC_EDGE, px[4][30]);
    TEST_ASSERT_EQUAL(DISC_PIC_EDGE, px[31][31]);
    TEST_ASSERT_EQUAL(DISC_PIC_BACK, px[20][31]);
    /* the outline, 4 x 55 pixels, and the slot, 40 x 4: nothing else */
    TEST_ASSERT_EQUAL_UINT(220 + 160, count(DISC_PIC_EDGE));
    TEST_ASSERT_EQUAL_UINT(64 * 64 - 380, count(DISC_PIC_BACK));
}

static void test_a_pc_is_in_two_halves_that_meet_between_the_drives(void) {
    /* 32 rows down the first picture; so the case's bottom, 55 of its own 64, is at 23 in the second */
    p.kind = DISC_PIC_PC_TOP;
    render();
    TEST_ASSERT_EQUAL(DISC_PIC_BACK, px[38][31]);
    TEST_ASSERT_EQUAL(DISC_PIC_HUB, px[32 + 8][31]); /* the monitor's frame */
    TEST_ASSERT_EQUAL(DISC_PIC_SCREEN, px[63][31]);  /* its screen, up to the edge */
    TEST_ASSERT_EQUAL_UINT(0, count(DISC_PIC_DISC) + count(DISC_PIC_SLEEVE) + count(DISC_PIC_HEAD));
    p.kind = DISC_PIC_PC_BOTTOM;
    render();
    TEST_ASSERT_EQUAL(DISC_PIC_SCREEN, px[0][31]); /* and on from it */
    TEST_ASSERT_EQUAL(DISC_PIC_HUB, px[4][31]);
    TEST_ASSERT_EQUAL(DISC_PIC_BACK, px[38 - 32][10]); /* beside the stand */
    TEST_ASSERT_EQUAL(DISC_PIC_HUB, px[23][31]);       /* the case */
    TEST_ASSERT_EQUAL(DISC_PIC_BACK, px[24][31]);
    TEST_ASSERT_EQUAL_UINT(0, count(DISC_PIC_DISC) + count(DISC_PIC_SLEEVE) + count(DISC_PIC_HEAD));
}

static void test_pictures_are_the_same_only_if_they_look_it(void) {
    disc_pic_t q = p;
    TEST_ASSERT_TRUE(disc_pic_same(&p, &q));
    q.angle = 1;
    TEST_ASSERT_FALSE(disc_pic_same(&p, &q));
    q = p;
    q.head = 1;
    TEST_ASSERT_FALSE(disc_pic_same(&p, &q));
    q = p;
    q.is_protected = true;
    TEST_ASSERT_FALSE(disc_pic_same(&p, &q));
    q = p;
    q.light = DISC_PIC_WRITING;
    TEST_ASSERT_FALSE(disc_pic_same(&p, &q));
    q.kind = DISC_PIC_PC_TOP;
    TEST_ASSERT_FALSE(disc_pic_same(&p, &q));
    p = q;
    p.angle = 3; /* a PC doesn't turn, but its light shows */
    TEST_ASSERT_TRUE(disc_pic_same(&p, &q));
    p.light = DISC_PIC_IDLE;
    TEST_ASSERT_FALSE(disc_pic_same(&p, &q));
    p.kind = q.kind = DISC_PIC_EMPTY; /* nothing of an empty drive changes */
    TEST_ASSERT_TRUE(disc_pic_same(&p, &q));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_every_pixel_is_a_colour_at_every_angle_and_head);
    RUN_TEST(test_a_disc_is_in_its_sleeve_inside_a_margin);
    RUN_TEST(test_the_index_hole_goes_round_clockwise);
    RUN_TEST(test_the_head_moves_up_the_slot_from_track_0_inwards);
    RUN_TEST(test_the_notch_is_covered_on_a_protected_disc);
    RUN_TEST(test_an_empty_drive_is_an_outline_with_a_slot);
    RUN_TEST(test_a_pc_is_in_two_halves_that_meet_between_the_drives);
    RUN_TEST(test_pictures_are_the_same_only_if_they_look_it);
    return UNITY_END();
}
