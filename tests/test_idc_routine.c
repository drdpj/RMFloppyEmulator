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
 * Code the 480Z runs in the unit that we recognise and do ourselves (core/idc_routine.h): RM's MOTOR 1.0a and the
 * tests of IDC4FT 1.0a. Expected answers are what each program takes as a healthy unit's, from its own pass tests,
 * and the timings are worked by hand from the code's T states (docs/protocol.md, "RM's test programs"). The
 * routines' behaviour is tested directly here, with no RM bytes; that the programs' own code is recognised needs
 * the programs, from testdata/software.
 */
#include "core/idc_routine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/disk.h"
#include "core/idc.h"
#include "support/fake480z.h"
#include "support/testdata.h"
#include "unity.h"

/* ---- drives that only turn -------------------------------------------------------------------------------------- */

static bool present[IDC_PHYS_DRIVES];
static uint32_t rot; /* every drive's position, in cells from the index */

static bool f_present(void *ctx, unsigned drv) {
    (void)ctx;
    return present[drv];
}
static unsigned f_cyls(void *ctx, unsigned drv) {
    (void)ctx;
    (void)drv;
    return 40u;
}
static disk_status_t f_load(void *ctx, unsigned drv, unsigned c, unsigned s, disk_track_t *t) {
    (void)ctx;
    (void)drv;
    (void)c;
    (void)s;
    (void)t;
    TEST_FAIL_MESSAGE("a routine read a track");
    return DISK_OK;
}
static disk_status_t f_save(void *ctx, unsigned drv, const disk_track_t *t) {
    (void)ctx;
    (void)drv;
    (void)t;
    TEST_FAIL_MESSAGE("a routine wrote a track");
    return DISK_OK;
}
static uint32_t f_position(void *ctx, unsigned drv) {
    (void)ctx;
    (void)drv;
    return rot;
}
static bool f_eight_inch(void *ctx, unsigned drv) {
    (void)ctx;
    (void)drv;
    return false;
}

static const idc_drives_t drives = {NULL, f_present, f_cyls, f_load, f_save, f_position, f_eight_inch};

static fake480z_t f;
static idc_t d;
static char idle_log[64]; /* each idle_hook call: 'i' idle, 'b' busy */
static size_t nidle;

static void on_idle(void *ctx, bool idle) {
    (void)ctx;
    if (nidle < sizeof idle_log - 1u) idle_log[nidle++] = idle ? 'i' : 'b';
}

void setUp(void) {
    memset(present, 0, sizeof present);
    rot = 0;
    memset(idle_log, 0, sizeof idle_log);
    nidle = 0;
}
void tearDown(void) {}

static void start(const fake_in_t *script, size_t n) {
    fake480z_init(&f, script, n);
    idc_init(&d, &f.io, NULL, 0);
    idc_set_drives(&d, &drives);
}

#define START(...)                                                                                                     \
    do {                                                                                                               \
        static const fake_in_t s_[] = {__VA_ARGS__};                                                                   \
        start(s_, sizeof s_ / sizeof s_[0]);                                                                           \
    } while (0)

#define EXPECT_OUT(...)                                                                                                \
    do {                                                                                                               \
        static const uint8_t w_[] = {__VA_ARGS__};                                                                     \
        TEST_ASSERT_EQUAL_size_t(sizeof w_, f.nout);                                                                   \
        TEST_ASSERT_EQUAL_HEX8_ARRAY(w_, f.out, sizeof w_);                                                            \
    } while (0)

/* Runs a routine as 0B would after its 00. */
static link_status_t run_routine(idc_routine_t r, uint8_t *result, bool *has_result) {
    *result = 0xEEu;
    *has_result = false;
    return idc_routine_run(&d, r, result, has_result);
}

/* ---- MOTOR: a byte for each revolution timed --------------------------------------------------------------------- */

/* The drive select byte MOTOR sets at E2C2 [MOTOR 01df-0213]: active low, 0E for A, 0D for B, 0B for E, 07 for F. */
static void motor_drive(uint8_t select) {
    d.ram[0xE2C2u % IDC_RAM_BYTES] = select;
}

#define REV_US      200000u  /* 300 rpm */
#define SPEED_OK    0x64u    /* 1900 + 100 passes of 100 us: 200.0 ms, the middle of 5A-6E [MOTOR 0432] */
#define NO_INDEX_US 901120u  /* 65536 polls of 55 T states at 4 MHz [routine E21C-E229] */
#define NOT_YET     FB(0x00) /* a byte the unit never takes: the 480Z still there, so pauses pass */

static void test_motor_sends_64_after_the_next_index_and_a_revolution_each_time(void) {
    START(FRESET);
    f.reset_after_out = 3; /* the 480Z resets the unit once three have come */
    present[0] = true;
    rot = DISK_CELLS_PER_REV / 4u; /* a quarter of the way round: the index comes in 150 ms */
    motor_drive(0x0E);
    uint8_t result;
    bool has_result;
    TEST_ASSERT_EQUAL(LINK_RESET, run_routine(IDC_ROUTINE_MOTOR_SPEED, &result, &has_result));
    EXPECT_OUT(SPEED_OK, SPEED_OK, SPEED_OK);
    TEST_ASSERT_EQUAL_size_t(6, f.pauses); /* to the index and round, three times */
    static const uint32_t want[] = {150000u, REV_US, 150000u, REV_US, 150000u, REV_US};
    TEST_ASSERT_EQUAL_UINT32_ARRAY(want, f.pause_us, 6);
    TEST_ASSERT_EQUAL_size_t(0, f.pause_at[1]); /* the byte goes after the revolution timed */
    TEST_ASSERT_EQUAL_size_t(1, f.pause_at[2]);
    TEST_ASSERT_EQUAL_size_t(3, f.polls); /* the 480Z is asked for a byte after each; the reset came at the third */
}

static void test_motor_at_the_index_waits_a_whole_revolution_for_the_next(void) {
    START(FRESET);
    f.reset_after_out = 1;
    present[0] = true;
    rot = 0;
    motor_drive(0x0E);
    uint8_t result;
    bool has_result;
    TEST_ASSERT_EQUAL(LINK_RESET, run_routine(IDC_ROUTINE_MOTOR_SPEED, &result, &has_result));
    TEST_ASSERT_EQUAL_UINT32(REV_US, f.pause_us[0]);
    TEST_ASSERT_EQUAL_UINT32(REV_US, f.pause_us[1]);
}

static void test_motor_ends_with_aa_in_a_when_the_480z_sends_aa(void) {
    START(FB(0xAA));
    present[0] = true;
    motor_drive(0x0E);
    uint8_t result;
    bool has_result;
    TEST_ASSERT_EQUAL(LINK_OK, run_routine(IDC_ROUTINE_MOTOR_SPEED, &result, &has_result));
    TEST_ASSERT_TRUE(has_result);
    TEST_ASSERT_EQUAL_HEX8(0xAA, result);
    EXPECT_OUT(SPEED_OK);
}

static void test_motor_measures_again_after_any_other_byte(void) {
    START(FB(0x55), FB(0xAA));
    present[1] = true;
    motor_drive(0x0D);
    uint8_t result;
    bool has_result;
    TEST_ASSERT_EQUAL(LINK_OK, run_routine(IDC_ROUTINE_MOTOR_SPEED, &result, &has_result));
    TEST_ASSERT_EQUAL_HEX8(0xAA, result);
    EXPECT_OUT(SPEED_OK, SPEED_OK);
}

static void test_motor_times_drive_b_when_e2c2_is_0d(void) {
    START(FRESET);
    f.reset_after_out = 1;
    present[1] = true; /* A is empty: A would give 00 */
    motor_drive(0x0D);
    uint8_t result;
    bool has_result;
    TEST_ASSERT_EQUAL(LINK_RESET, run_routine(IDC_ROUTINE_MOTOR_SPEED, &result, &has_result));
    EXPECT_OUT(SPEED_OK);
}

static void test_motor_with_no_disc_sends_00_when_the_wait_for_an_index_gives_up(void) {
    START(FRESET);
    f.reset_after_out = 2;
    motor_drive(0x0E);
    uint8_t result;
    bool has_result;
    TEST_ASSERT_EQUAL(LINK_RESET, run_routine(IDC_ROUTINE_MOTOR_SPEED, &result, &has_result));
    EXPECT_OUT(0x00, 0x00);
    TEST_ASSERT_EQUAL_UINT32(NO_INDEX_US, f.pause_us[0]);
    TEST_ASSERT_EQUAL_UINT32(NO_INDEX_US, f.pause_us[1]);
}

static void test_motor_on_a_drive_the_unit_does_not_have_sends_00(void) {
    START(FRESET);
    f.reset_after_out = 1;
    present[0] = present[1] = true;
    motor_drive(0x0B); /* drive E */
    uint8_t result;
    bool has_result;
    TEST_ASSERT_EQUAL(LINK_RESET, run_routine(IDC_ROUTINE_MOTOR_SPEED, &result, &has_result));
    EXPECT_OUT(0x00);
}

static void test_motor_is_idle_while_it_waits_and_busy_otherwise(void) {
    START(FB(0xAA));
    present[0] = true;
    motor_drive(0x0E);
    d.idle_hook = on_idle;
    uint8_t result;
    bool has_result;
    TEST_ASSERT_EQUAL(LINK_OK, run_routine(IDC_ROUTINE_MOTOR_SPEED, &result, &has_result));
    TEST_ASSERT_EQUAL_STRING("ibib", idle_log);
}

/* ---- IDC4FT: a healthy unit's answers ---------------------------------------------------------------------------- */

static void check_result(idc_routine_t r, uint8_t want) {
    START(NOT_YET);
    uint8_t result;
    bool has_result;
    TEST_ASSERT_EQUAL(LINK_OK, run_routine(r, &result, &has_result));
    TEST_ASSERT_TRUE(has_result);
    TEST_ASSERT_EQUAL_HEX8(want, result);
    TEST_ASSERT_EQUAL_size_t(0, f.nout);
}

/* "DOWNLOADING FAILED" unless 02 [IDC4FT 0326-032b]: the code is LD A,02 / RET */
static void test_ft_download_check_returns_02(void) {
    check_result(IDC_ROUTINE_FT_ACK, 0x02);
}

/* "RAM SIZE TEST FAILED" unless 02 [IDC4FT 0334-033c]; 8 at E400, then 2 at EC00, the same byte in 2 KB */
static void test_ft_ram_size_reads_back_2_from_2_kb_mirrored(void) {
    check_result(IDC_ROUTINE_FT_RAM_SIZE, 0x02);
}

/* "PATTERN TEST FAILED" unless 02 [IDC4FT 0353-0358] */
static void test_ft_ram_pattern_returns_02(void) {
    check_result(IDC_ROUTINE_FT_RAM_PATTERN, 0x02);
}

/* "NOP TEST FAILED" unless 02 [IDC4FT 035e-0366] */
static void test_ft_nop_returns_02(void) {
    check_result(IDC_ROUTINE_FT_NOP, 0x02);
}

/* 10-13 name a fault, 00 passes [IDC4FT 057b-059e] */
static void test_ft_ctc_returns_00(void) {
    check_result(IDC_ROUTINE_FT_CTC, 0x00);
}

/* 55 passes, 20 "RS232 DEAD", 0-6 a rate [IDC4FT 0692-06b9] */
static void test_ft_aux_port_data_returns_55(void) {
    check_result(IDC_ROUTINE_FT_SIO_DATA, 0x55);
}

/* AA passes, 21-25 a line [IDC4FT 06c2-06ec] */
static void test_ft_aux_port_lines_return_aa(void) {
    check_result(IDC_ROUTINE_FT_SIO_LINES, 0xAA);
}

/* 65 passes, 31 too few waits, 32 too many, 33 the checksum [IDC4FT 0910-0927] */
static void test_ft_rom_checksum_and_waits_return_65(void) {
    check_result(IDC_ROUTINE_FT_ROM_WAITS, 0x65);
}

/* ROM service 0 gives HL = 314D in IDC 3.1 [IDC3 01f4: 21 4D 31], as our 11 answers 31 */
static void test_ft_rom_id_is_idc_3_1_s_and_idc4ft_takes_it_as_revision_i_with_two_drives(void) {
    check_result(IDC_ROUTINE_FT_ROM_ID, 0x4D);
    TEST_ASSERT_EQUAL_CHAR('I', (0x4D >> 3) + '@'); /* the letter must be 'C' or later [IDC4FT 0946-097e] */
    TEST_ASSERT_EQUAL_HEX8(0x00, 0x4D & 0x02);      /* bit 1 clear: two drives [IDC4FT 093f, 0c19-0c21] */
}

/*
 * 74LS123, 220K and 150uF [IDC sch sheet 3]: 0.37 x 220000 x 0.000150 = 12.21 s; CTC1 counts 16 ms periods, so
 * 763 = 02FB. IDC4FT passes 16 x the count, 12208 ms, as 8000-14999 [IDC4FT 0ad2-0ae1].
 */
static void test_ft_motor_mono_holds_12_2_s_then_sends_40_and_its_count(void) {
    START(NOT_YET);
    uint8_t result;
    bool has_result;
    TEST_ASSERT_EQUAL(LINK_OK, run_routine(IDC_ROUTINE_FT_MOTOR_MONO, &result, &has_result));
    EXPECT_OUT(0x40, 0xFB);
    TEST_ASSERT_TRUE(has_result);
    TEST_ASSERT_EQUAL_HEX8(0x02, result);
    TEST_ASSERT_EQUAL_size_t(1, f.pauses);
    TEST_ASSERT_EQUAL_UINT32(12210000u, f.pause_us[0]);
    TEST_ASSERT_EQUAL_size_t(0, f.pause_at[0]); /* nothing until the monostable drops */
    unsigned ms = 16u * 0x02FBu;
    TEST_ASSERT_TRUE(ms >= 8000u && ms < 15000u);
}

static void test_ft_led_never_returns_and_the_480z_s_reset_ends_it(void) {
    START(FRESET);
    uint8_t result;
    bool has_result = true;
    TEST_ASSERT_EQUAL(LINK_RESET, idc_routine_run(&d, IDC_ROUTINE_FT_LED, &result, &has_result));
    TEST_ASSERT_FALSE(has_result);
    TEST_ASSERT_EQUAL_size_t(0, f.nout);
}

/* 4000h passes of DEC BC, LD A,B, OR C, JR NZ: 26 T states, 106.5 ms at 4 MHz, for each half [routine E010-E018] */
static void test_ft_led_with_no_reset_goes_on_flashing_and_sends_nothing(void) {
    START(NOT_YET);
    uint8_t result;
    bool has_result;
    TEST_ASSERT_EQUAL(LINK_CLOSED, run_routine(IDC_ROUTINE_FT_LED, &result, &has_result)); /* the fake gives up */
    TEST_ASSERT_TRUE(f.pauses > 1000u);
    TEST_ASSERT_EQUAL_UINT32(106500u, f.pause_us[0]);
    TEST_ASSERT_EQUAL_size_t(0, f.nout);
}

static void test_unknown_code_is_not_a_routine(void) {
    static uint8_t ram[IDC_RAM_BYTES];
    TEST_ASSERT_EQUAL(IDC_ROUTINE_NONE, idc_routine_identify(ram, 0xE000));
    TEST_ASSERT_EQUAL(IDC_ROUTINE_NONE, idc_routine_identify(ram, 0xE200));
}

/* ---- the programs' own code, uploaded (0A) and run (0B) as they do it (testdata/software) ---------------------- */

#define FT_PROGRAM    "IDC4FT.COM"
#define MOTOR_PROGRAM "MOTOR.COM"
#define COM_BASE      0x0100u
#define MAX_PROGRAM   8192u

static uint8_t program[MAX_PROGRAM];

static void load_program(const char *name) {
    RMFE_NEEDS_TESTDATA();
    const char *dir = getenv("RMFE_TESTDATA");
    TEST_ASSERT_NOT_NULL_MESSAGE(dir, "RMFE_TESTDATA not set");
    char path[1024];
    snprintf(path, sizeof path, "%s/software/%s", dir, name);
    FILE *fp = fopen(path, "rb");
    TEST_ASSERT_NOT_NULL_MESSAGE(fp, path);
    memset(program, 0, sizeof program);
    size_t got = fread(program, 1, sizeof program, fp);
    fclose(fp);
    TEST_ASSERT_TRUE(got > 0u);
}

/*
 * Appends the upload of the program's block at addr (its load address and length, low byte first, then the code
 * [IDC4FT 154d-158f, MOTOR 0538-0583]), after patches (offset into the code, byte), as 0A with its check.
 */
typedef struct {
    uint16_t offset;
    uint8_t value;
} patch_t;

static size_t add_upload(fake_in_t *s, size_t n, uint16_t addr, const patch_t *patches, size_t npatches) {
    const uint8_t *b = &program[addr - COM_BASE];
    uint16_t len = (uint16_t)(b[2] | b[3] << 8);
    static uint8_t code[0x200];
    TEST_ASSERT_TRUE(len <= sizeof code);
    memcpy(code, b + 4, len);
    for (size_t i = 0; i < npatches; i++)
        code[patches[i].offset] = patches[i].value;
    s[n++] = (fake_in_t)FB(0x0A);
    n = fake_bytes(s, n, b, 4);
    n = fake_bytes(s, n, code, len);
    uint16_t sum = 0;
    for (size_t i = 0; i < len; i++)
        sum = (uint16_t)(sum + code[i]);
    uint16_t check = (uint16_t)(0u - sum);
    s[n++] = (fake_in_t)FB(check & 0xFFu);
    s[n++] = (fake_in_t)FB(check >> 8);
    return n;
}

static size_t add_run(fake_in_t *s, size_t n, uint16_t at) {
    s[n++] = (fake_in_t)FB(0x0B);
    s[n++] = (fake_in_t)FB(at & 0xFFu);
    s[n++] = (fake_in_t)FB(at >> 8);
    return n;
}

static fake_in_t script[1200];

static void run_script(size_t n) {
    fake480z_init(&f, script, n);
    idc_init(&d, &f.io, NULL, 0);
    idc_set_drives(&d, &drives);
    idc_run(&d);
}

/* The count the program writes into two blocks for a unit with 2 KB of RAM [IDC4FT 033f-034a] */
static const patch_t ft_count_2k_nop[] = {{8, 0x21}, {9, 0x05}};
static const patch_t ft_count_2k_pattern[] = {{4, 0x21}, {5, 0x05}};

/* One IDC4FT block, uploaded and run, then 11 to show the unit is back at its idle loop. */
static void check_ft_block(uint16_t addr, const patch_t *patches, size_t npatches, const uint8_t *want, size_t nwant,
                           bool reset_after) {
    load_program(FT_PROGRAM);
    size_t n = add_upload(script, 0, addr, patches, npatches);
    n = add_run(script, n, 0xE000);
    if (reset_after) script[n++] = (fake_in_t)FRESET;
    script[n++] = (fake_in_t)FB(0x11);
    run_script(n);
    static uint8_t full[16];
    static const uint8_t head[] = {0x00, 0x00, 0x00, 0x00, 0x00}; /* 0A's three, 0B's two before the CALL */
    memcpy(full, head, sizeof head);
    if (nwant) memcpy(full + sizeof head, want, nwant);
    full[sizeof head + nwant] = 0x00; /* 11: its accept byte, then the version */
    full[sizeof head + nwant + 1u] = 0x31;
    TEST_ASSERT_EQUAL_size_t(sizeof head + nwant + 2u, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(full, f.out, f.nout);
}

#define NPATCH(p) (sizeof(p) / sizeof((p)[0]))

static void check_ft(uint16_t addr, uint8_t want) {
    check_ft_block(addr, NULL, 0, &want, 1, false);
}

static void test_real_idc4ft_test_2_code_is_answered_as_a_healthy_unit(void) {
    check_ft(0x043E, 0x02);
    check_ft(0x0445, 0x02);
    const uint8_t two = 0x02;
    check_ft_block(0x051A, ft_count_2k_pattern, NPATCH(ft_count_2k_pattern), &two, 1, false);
    check_ft_block(0x0457, ft_count_2k_nop, NPATCH(ft_count_2k_nop), &two, 1, false);
}

static void test_real_idc4ft_tests_3_to_5_code_is_answered_as_a_healthy_unit(void) {
    check_ft(0x062A, 0x00);
    check_ft(0x07BC, 0x55);
    check_ft(0x0857, 0xAA);
    check_ft(0x0A34, 0x65);
    check_ft(0x0A7D, 0x4D);
}

static void test_real_idc4ft_test_6_motor_mono_code_sends_40_and_its_count(void) {
    static const uint8_t want[] = {0x40, 0xFB, 0x02};
    check_ft_block(0x0B78, NULL, 0, want, sizeof want, false);
}

/* Test 11: the LED's code never returns; the 480Z's reset ends it, and 11 is then served [IDC4FT 12d1-1330]. */
static void test_real_idc4ft_test_11_led_code_runs_until_the_reset(void) {
    check_ft_block(0x146B, NULL, 0, NULL, 0, true);
}

static void test_real_idc4ft_code_with_a_byte_changed_is_not_recognised(void) {
    load_program(FT_PROGRAM);
    static const patch_t changed[] = {{0x10, 0x00}};
    size_t n = add_upload(script, 0, 0x062A, changed, 1);
    n = add_run(script, n, 0xE000);
    run_script(n);
    static const uint8_t want[] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x40}; /* unknown code: 40 [core/idc.c] */
    TEST_ASSERT_EQUAL_size_t(sizeof want, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
}

/* MOTOR's T test [MOTOR 0222-027c]: drive A's code, two bytes, the 480Z's reset; then B's. Its drive byte E2C2 is
 * at code offset C2. */
static void test_real_motor_code_times_each_drive_until_the_480z_resets_the_unit(void) {
    load_program(MOTOR_PROGRAM);
    present[0] = present[1] = true;
    const patch_t a[] = {{0xC2, 0x0E}}, b[] = {{0xC2, 0x0D}};
    size_t n = add_upload(script, 0, 0x0470, a, 1);
    n = add_run(script, n, 0xE200);
    script[n++] = (fake_in_t)FRESET;
    n = add_upload(script, n, 0x0470, b, 1);
    n = add_run(script, n, 0xE200);
    script[n++] = (fake_in_t)FRESET;
    fake480z_init(&f, script, n);
    f.reset_after_out = 3 + 2 + 2; /* 0A, 0B, then two speeds */
    idc_init(&d, &f.io, NULL, 0);
    idc_set_drives(&d, &drives);
    TEST_ASSERT_EQUAL(LINK_OK, idc_serve_one(&d));    /* 0A for A */
    TEST_ASSERT_EQUAL(LINK_RESET, idc_serve_one(&d)); /* 0B: two speeds, then the reset */
    TEST_ASSERT_EQUAL(LINK_OK, idc_serve_one(&d));    /* 0A for B */
    f.reset_after_out = f.nout + 2 + 3;
    TEST_ASSERT_EQUAL(LINK_RESET, idc_serve_one(&d)); /* 0B: three speeds */
    static const uint8_t want[] = {0x00, 0x00, 0x00, 0x00, 0x00,     SPEED_OK, SPEED_OK, 0x00,
                                   0x00, 0x00, 0x00, 0x00, SPEED_OK, SPEED_OK, SPEED_OK};
    TEST_ASSERT_EQUAL_size_t(sizeof want, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_motor_sends_64_after_the_next_index_and_a_revolution_each_time);
    RUN_TEST(test_motor_at_the_index_waits_a_whole_revolution_for_the_next);
    RUN_TEST(test_motor_ends_with_aa_in_a_when_the_480z_sends_aa);
    RUN_TEST(test_motor_measures_again_after_any_other_byte);
    RUN_TEST(test_motor_times_drive_b_when_e2c2_is_0d);
    RUN_TEST(test_motor_with_no_disc_sends_00_when_the_wait_for_an_index_gives_up);
    RUN_TEST(test_motor_on_a_drive_the_unit_does_not_have_sends_00);
    RUN_TEST(test_motor_is_idle_while_it_waits_and_busy_otherwise);
    RUN_TEST(test_ft_download_check_returns_02);
    RUN_TEST(test_ft_ram_size_reads_back_2_from_2_kb_mirrored);
    RUN_TEST(test_ft_ram_pattern_returns_02);
    RUN_TEST(test_ft_nop_returns_02);
    RUN_TEST(test_ft_ctc_returns_00);
    RUN_TEST(test_ft_aux_port_data_returns_55);
    RUN_TEST(test_ft_aux_port_lines_return_aa);
    RUN_TEST(test_ft_rom_checksum_and_waits_return_65);
    RUN_TEST(test_ft_rom_id_is_idc_3_1_s_and_idc4ft_takes_it_as_revision_i_with_two_drives);
    RUN_TEST(test_ft_motor_mono_holds_12_2_s_then_sends_40_and_its_count);
    RUN_TEST(test_ft_led_never_returns_and_the_480z_s_reset_ends_it);
    RUN_TEST(test_ft_led_with_no_reset_goes_on_flashing_and_sends_nothing);
    RUN_TEST(test_unknown_code_is_not_a_routine);
    RUN_TEST(test_real_idc4ft_test_2_code_is_answered_as_a_healthy_unit);
    RUN_TEST(test_real_idc4ft_tests_3_to_5_code_is_answered_as_a_healthy_unit);
    RUN_TEST(test_real_idc4ft_test_6_motor_mono_code_sends_40_and_its_count);
    RUN_TEST(test_real_idc4ft_test_11_led_code_runs_until_the_reset);
    RUN_TEST(test_real_idc4ft_code_with_a_byte_changed_is_not_recognised);
    RUN_TEST(test_real_motor_code_times_each_drive_until_the_480z_resets_the_unit);
    return UNITY_END();
}
