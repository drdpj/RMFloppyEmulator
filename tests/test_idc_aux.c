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
 * The aux port (core/aux_port.h, core/idc_aux.h): the ROM's commands 12-15 and 17, and the Prestel software's modem
 * routine, which 0B runs when it recognises it. Expected bytes are from the IDC3 ROM and the routine as
 * docs/protocol.md describes them ("The aux port", "Something does use them").
 */
#include "core/idc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/aux_port.h"
#include "core/idc_aux.h"
#include "core/idc_routine.h"
#include "support/fake480z.h"
#include "support/testdata.h"
#include "unity.h"

/* ---- a peripheral on the aux port ------------------------------------------------------------------------------ */

typedef struct {
    uint8_t in[64]; /* what the peripheral has sent, waiting */
    size_t nin, pos;
    uint8_t out[64]; /* what the unit sent it */
    size_t nout;
    bool tx_full;
    unsigned configured;
    aux_format_t format;
    char lines[8]; /* each line() call: 'o' opened, 'c' closed */
    size_t nlines;
} fake_aux_t;

static fake_aux_t a;

static void fa_configure(void *ctx, const aux_format_t *f) {
    (void)ctx;
    a.configured++;
    a.format = *f;
}
static bool fa_rx_ready(void *ctx) {
    (void)ctx;
    return a.pos < a.nin;
}
static uint8_t fa_rx(void *ctx) {
    (void)ctx;
    TEST_ASSERT_TRUE_MESSAGE(a.pos < a.nin, "rx() with nothing waiting");
    return a.in[a.pos++];
}
/* Nothing more will come: the test's end, as an empty script is the link's. */
static link_status_t fa_wait_rx(void *ctx) {
    (void)ctx;
    return a.pos < a.nin ? LINK_OK : LINK_CLOSED;
}
static bool fa_tx_ready(void *ctx) {
    (void)ctx;
    return !a.tx_full;
}
static link_status_t fa_tx(void *ctx, uint8_t c) {
    (void)ctx;
    TEST_ASSERT_TRUE(a.nout < sizeof a.out);
    a.out[a.nout++] = c;
    return LINK_OK;
}

static void fa_line(void *ctx, bool open) {
    (void)ctx;
    TEST_ASSERT_TRUE(a.nlines < sizeof a.lines - 1u);
    a.lines[a.nlines++] = open ? 'o' : 'c';
}

static const aux_io_t aux_io = {NULL, fa_configure, fa_rx_ready, fa_rx, fa_wait_rx, fa_tx_ready, fa_tx, fa_line};

static fake480z_t f;
static idc_t d;

void setUp(void) {
    memset(&a, 0, sizeof a);
}
void tearDown(void) {}

static void peripheral_sends(const char *s) {
    a.nin = strlen(s);
    memcpy(a.in, s, a.nin);
}

static void run(const fake_in_t *script, size_t n) {
    fake480z_init(&f, script, n);
    idc_init(&d, &f.io, NULL, 0);
    idc_set_aux(&d, &aux_io);
    idc_run(&d);
}

#define RUN(...)                                                                                                       \
    do {                                                                                                               \
        static const fake_in_t s_[] = {__VA_ARGS__};                                                                   \
        run(s_, sizeof s_ / sizeof s_[0]);                                                                             \
    } while (0)

#define EXPECT_OUT(...)                                                                                                \
    do {                                                                                                               \
        static const uint8_t w_[] = {__VA_ARGS__};                                                                     \
        TEST_ASSERT_EQUAL_size_t(sizeof w_, f.nout);                                                                   \
        TEST_ASSERT_EQUAL_HEX8_ARRAY(w_, f.out, sizeof w_);                                                            \
    } while (0)

#define EXPECT_AUX(...)                                                                                                \
    do {                                                                                                               \
        static const uint8_t w_[] = {__VA_ARGS__};                                                                     \
        TEST_ASSERT_EQUAL_size_t(sizeof w_, a.nout);                                                                   \
        TEST_ASSERT_EQUAL_HEX8_ARRAY(w_, a.out, sizeof w_);                                                            \
    } while (0)

/* ---- the ROM's commands ------------------------------------------------------------------------------------------ */

/* The CTC's time constants worked by hand: 4 MHz / 16 / 8E / 16 = 110; 2 MHz / 68 / 16 = 1201; 4 MHz / 16 / D0 / 16
 * = 75. */
static void test_rate_codes_are_the_ctc_s_rates(void) {
    const uint32_t want[] = {110, 300, 600, 1200, 2400, 4800, 9600, 75, 150};
    for (uint8_t i = 0; i < AUX_RATE_CODES; i++)
        TEST_ASSERT_EQUAL_UINT32(want[i], aux_rate_baud(i));
    TEST_ASSERT_EQUAL_UINT32(0, aux_rate_baud(AUX_RATE_CODES));
}

static void test_set_rate_takes_0_to_7_at_8n2_and_answers_00(void) {
    RUN(FB(0x12), FB(0x03), FB(0x12), FB(0x08));
    EXPECT_OUT(0x00, 0x00, 0x00, 0x20); /* accept and 00; accept and 20 for code 8 [IDC3 0dd2, 0edd] */
    TEST_ASSERT_EQUAL_UINT(1, a.configured);
    TEST_ASSERT_EQUAL_UINT32(1200, a.format.rx_baud);
    TEST_ASSERT_EQUAL_UINT32(1200, a.format.tx_baud);
    TEST_ASSERT_EQUAL_UINT8(8, a.format.data_bits);
    TEST_ASSERT_EQUAL_UINT8(2, a.format.stop_bits);
    TEST_ASSERT_EQUAL(AUX_PARITY_NONE, a.format.parity);
}

static void test_transmit_sends_the_stream_with_10_escaping_and_16_ending(void) {
    RUN(FB(0x13), FB('H'), FB(0x10), FB(0x16), FB(0x10), FB(0x10), FB('i'), FB(0x16), FB(0x11));
    EXPECT_OUT(0x00, 0x00, 0x00, 0x31); /* accept, the end's 00, then 11 is served */
    EXPECT_AUX('H', 0x16, 0x10, 'i');
}

static void test_receive_status_is_ff_when_a_character_waits(void) {
    peripheral_sends("A");
    RUN(FB(0x14), FB(0x15), FB(0x14));
    EXPECT_OUT(0x00, 0xFF, 0x00, 'A', 0x00, 0x00);
}

static void test_receive_waits_for_a_character(void) {
    RUN(FB(0x15)); /* nothing comes: the wait doesn't end until the fake says so */
    EXPECT_OUT(0x00);
}

static void test_transmit_status_is_ff_when_the_transmitter_can_take_one(void) {
    a.tx_full = true;
    RUN(FB(0x17));
    EXPECT_OUT(0x00, 0x00);
    a.tx_full = false;
    RUN(FB(0x17));
    EXPECT_OUT(0x00, 0xFF);
}

static void test_with_no_port_receive_status_is_00_and_transmit_goes_nowhere(void) {
    static const fake_in_t s[] = {FB(0x14), FB(0x17), FB(0x13), FB('x'), FB(0x16)};
    fake480z_init(&f, s, sizeof s / sizeof s[0]);
    idc_init(&d, &f.io, NULL, 0);
    idc_run(&d);
    EXPECT_OUT(0x00, 0x00, 0x00, 0xFF, 0x00, 0x00);
}

/* ---- the Prestel routine, run directly ------------------------------------------------------------------------- */

static uint8_t result;
static bool has_result;

static void run_routine(const fake_in_t *script, size_t n) {
    fake480z_init(&f, script, n);
    idc_init(&d, &f.io, NULL, 0);
    idc_set_aux(&d, &aux_io);
    (void)idc_routine_prestel(&d, &result, &has_result);
}

#define ROUTINE(...)                                                                                                   \
    do {                                                                                                               \
        static const fake_in_t s_[] = {__VA_ARGS__};                                                                   \
        run_routine(s_, sizeof s_ / sizeof s_[0]);                                                                     \
    } while (0)

/* BASICSV4's defaults: type 8, receive 3 (1200), transmit 7 (75) [BASICSV4 3b05-3b07]. */
#define OPEN FB(0x17), FB(0x08), FB(0x03), FB(0x07)

static void test_routine_opens_the_port_at_7e1_receiving_1200_sending_75(void) {
    ROUTINE(OPEN, FB(0x1B));
    EXPECT_OUT(0x00, 0x00, 0x00); /* 17, its parameters, 1B */
    TEST_ASSERT_EQUAL_UINT32(1200, a.format.rx_baud);
    TEST_ASSERT_EQUAL_UINT32(75, a.format.tx_baud);
    TEST_ASSERT_EQUAL_UINT8(7, a.format.data_bits);
    TEST_ASSERT_EQUAL_UINT8(1, a.format.stop_bits);
    TEST_ASSERT_EQUAL(AUX_PARITY_EVEN, a.format.parity);
    TEST_ASSERT_FALSE(has_result); /* 1B goes back to the idle loop: 0B sends nothing more */
}

static void test_routine_without_17_first_returns_40(void) {
    ROUTINE(FB(0x18));
    TEST_ASSERT_EQUAL_size_t(0, f.nout);
    TEST_ASSERT_TRUE(has_result);
    TEST_ASSERT_EQUAL_HEX8(0x40, result);
}

static void test_routine_rate_codes_of_9_or_more_leave_the_rate(void) {
    ROUTINE(FB(0x17), FB(0x08), FB(0x09), FB(0x05), FB(0x1B));
    TEST_ASSERT_EQUAL_UINT32(9600, a.format.rx_baud); /* as idc_init leaves it */
    TEST_ASSERT_EQUAL_UINT32(4800, a.format.tx_baud);
}

/* Status: 8251 order, bit 0 transmitter ready, bit 1 a character waiting, bit 2 all sent, bit 6 RR0's bit 0 again. */
static void test_routine_status_receive_and_transmit(void) {
    peripheral_sends("\xC1"); /* 'A' with its eighth bit set: a 7-bit port reads 41 */
    ROUTINE(OPEN, FB(0x18), FB(0x19), FB(0x18), FB(0x1A), FB(0xD0), FB(0x1C));
    EXPECT_OUT(0x00, 0x00, /* 17 */
               0x00, 0x47, /* 18: tx ready, all sent, rx ready (both bits) */
               0x00, 0x41, /* 19 */
               0x00, 0x05, /* 18: nothing waiting */
               0x00);      /* 1A; the character gets no reply */
    EXPECT_AUX(0x50);      /* D0 sent as 7 bits */
    TEST_ASSERT_TRUE(has_result);
    TEST_ASSERT_EQUAL_HEX8(0x00, result); /* 1C returns 00 */
}

static void test_routine_status_with_the_transmitter_busy(void) {
    a.tx_full = true;
    ROUTINE(OPEN, FB(0x18), FB(0x1B));
    EXPECT_OUT(0x00, 0x00, 0x00, 0x00, 0x00);
}

static void test_routine_receive_with_nothing_waiting_gives_the_last_character_again(void) {
    peripheral_sends("Z");
    ROUTINE(OPEN, FB(0x19), FB(0x19), FB(0x1B));
    EXPECT_OUT(0x00, 0x00, 0x00, 'Z', 0x00, 'Z', 0x00);
}

static void test_routine_unknown_command_returns_40(void) {
    ROUTINE(OPEN, FB(0x02));
    EXPECT_OUT(0x00, 0x00);
    TEST_ASSERT_TRUE(has_result);
    TEST_ASSERT_EQUAL_HEX8(0x40, result);
}

static void test_routine_ends_on_a_reset_and_the_next_command_is_served(void) {
    RUN(FB(0x0B), FB(0x00), FB(0xE2), FRESET, FB(0x11)); /* E200 holds nothing we know: answered 40 */
    EXPECT_OUT(0x00, 0x00, 0x40, 0x00, 0x31);
}

/* The line is open from 17 until the routine is left, however it is left. */
static void test_routine_opens_the_line_at_17_and_closes_it_at_1b(void) {
    ROUTINE(OPEN, FB(0x18), FB(0x1B));
    TEST_ASSERT_EQUAL_STRING("oc", a.lines);
}

static void test_routine_closes_the_line_when_left_by_1c_an_unknown_command_or_a_reset(void) {
    ROUTINE(OPEN, FB(0x1C));
    TEST_ASSERT_EQUAL_STRING("oc", a.lines);
    memset(&a, 0, sizeof a);
    ROUTINE(OPEN, FB(0x02));
    TEST_ASSERT_EQUAL_STRING("oc", a.lines);
    memset(&a, 0, sizeof a);
    ROUTINE(OPEN, FRESET);
    TEST_ASSERT_EQUAL_STRING("oc", a.lines);
}

static struct {
    bool idle;
    size_t pos; /* script items the 480Z had sent by then */
} idle_calls[16];
static unsigned n_idle;

static void record_idle(void *ctx, bool idle) {
    (void)ctx;
    TEST_ASSERT_TRUE(n_idle < sizeof idle_calls / sizeof idle_calls[0]);
    idle_calls[n_idle].idle = idle;
    idle_calls[n_idle++].pos = f.pos;
}

/* Between the routine's calls the unit is idle, so the menu can work on the card during a whole Prestel session;
 * not while it waits for 17's parameters or 1A's character. */
static void test_routine_is_idle_only_while_it_waits_for_its_next_call(void) {
    static const fake_in_t s[] = {OPEN, FB(0x18), FB(0x1A), FB('x'), FB(0x1B)};
    fake480z_init(&f, s, sizeof s / sizeof s[0]);
    idc_init(&d, &f.io, NULL, 0);
    idc_set_aux(&d, &aux_io);
    n_idle = 0;
    d.idle_hook = record_idle;
    (void)idc_routine_prestel(&d, &result, &has_result);
    const bool want_idle[] = {true, false, true, false, true, false};
    const size_t want_pos[] = {4, 5, 5, 6, 7, 8};
    TEST_ASSERT_EQUAL_UINT(6, n_idle);
    for (unsigned i = 0; i < 6; i++) {
        TEST_ASSERT_EQUAL(want_idle[i], idle_calls[i].idle);
        TEST_ASSERT_EQUAL_UINT(want_pos[i], idle_calls[i].pos);
    }
    TEST_ASSERT_FALSE(has_result);
}

static void test_routine_without_17_never_opens_the_line(void) {
    ROUTINE(FB(0x18));
    TEST_ASSERT_EQUAL_STRING("", a.lines);
}

/* The ROM's commands have no closing: 12 opens the line for good. */
static void test_set_rate_opens_the_line(void) {
    RUN(FB(0x12), FB(0x05));
    TEST_ASSERT_EQUAL_STRING("o", a.lines);
}

static void test_unknown_code_is_not_taken_for_the_routine(void) {
    static uint8_t ram[IDC_RAM_BYTES];
    TEST_ASSERT_EQUAL(IDC_ROUTINE_NONE, idc_routine_identify(ram, 0xE200));
}

/* ---- the real routine, uploaded and run as the Prestel software does (testdata/software) ----------------------- */

/* Reads the routine's upload block (address, length, data, check) from a program at a file offset. */
static size_t real_upload(const char *name, long offset, fake_in_t *s, size_t cap) {
    RMFE_NEEDS_TESTDATA();
    const char *dir = getenv("RMFE_TESTDATA");
    TEST_ASSERT_NOT_NULL_MESSAGE(dir, "RMFE_TESTDATA not set");
    char path[1024];
    snprintf(path, sizeof path, "%s/software/%s", dir, name);
    FILE *fp = fopen(path, "rb");
    TEST_ASSERT_NOT_NULL_MESSAGE(fp, path);
    static uint8_t block[4 + 0x1FE + 2];
    TEST_ASSERT_EQUAL_INT(0, fseek(fp, offset, SEEK_SET));
    size_t got = fread(block, 1, sizeof block, fp);
    fclose(fp);
    TEST_ASSERT_EQUAL_size_t(sizeof block, got);
    TEST_ASSERT_EQUAL_HEX8(0x00, block[0]); /* E200, 01FE bytes (docs/protocol.md) */
    TEST_ASSERT_EQUAL_HEX8(0xE2, block[1]);
    TEST_ASSERT_EQUAL_HEX8(0xFE, block[2]);
    TEST_ASSERT_EQUAL_HEX8(0x01, block[3]);
    size_t n = 0;
    s[n++] = (fake_in_t)FB(0x0A);
    n = fake_bytes(s, n, block, sizeof block);
    TEST_ASSERT_TRUE(n <= cap);
    return n;
}

/* As BASICSV4 does it [BASICSV4 4b68-4b96, 469b-46d6, 46eb]: upload, 0B E200, 17 8 3 7, a character each way,
 * then 1B; and then a disc command (11 here) is served as usual. */
static void check_real_routine(const char *name, long offset) {
    static fake_in_t s[700];
    size_t n = real_upload(name, offset, s, sizeof s / sizeof s[0] - 16);
    const fake_in_t tail[] = {FB(0x0B), FB(0x00), FB(0xE2), OPEN,     FB(0x18),
                              FB(0x19), FB(0x1A), FB('*'),  FB(0x1B), FB(0x11)};
    memcpy(s + n, tail, sizeof tail);
    n += sizeof tail / sizeof tail[0];
    peripheral_sends("P");
    run(s, n);
    EXPECT_OUT(0x00, 0x00, 0x00, /* 0A: accept, parameters, checksum */
               0x00, 0x00,       /* 0B: accept, then 00 before the CALL */
               0x00, 0x00,       /* 17 */
               0x00, 0x47,       /* 18 */
               0x00, 'P',        /* 19 */
               0x00,             /* 1A */
               0x00,             /* 1B */
               0x00, 0x31);      /* 11 */
    EXPECT_AUX('*');
}

static void test_real_routine_from_telesoftware_basicsv4_is_recognised_and_run(void) {
    check_real_routine("BASICSV4.COM", 0x4D00); /* loaded at 4E00 [BASICSV4 4b6d] */
}

static void test_real_routine_from_microviewdata_display_is_recognised_and_run(void) {
    check_real_routine("DISPLAY.COM", 0x4781); /* loaded at 4881 */
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_rate_codes_are_the_ctc_s_rates);
    RUN_TEST(test_set_rate_takes_0_to_7_at_8n2_and_answers_00);
    RUN_TEST(test_transmit_sends_the_stream_with_10_escaping_and_16_ending);
    RUN_TEST(test_receive_status_is_ff_when_a_character_waits);
    RUN_TEST(test_receive_waits_for_a_character);
    RUN_TEST(test_transmit_status_is_ff_when_the_transmitter_can_take_one);
    RUN_TEST(test_with_no_port_receive_status_is_00_and_transmit_goes_nowhere);
    RUN_TEST(test_routine_opens_the_port_at_7e1_receiving_1200_sending_75);
    RUN_TEST(test_routine_without_17_first_returns_40);
    RUN_TEST(test_routine_rate_codes_of_9_or_more_leave_the_rate);
    RUN_TEST(test_routine_status_receive_and_transmit);
    RUN_TEST(test_routine_status_with_the_transmitter_busy);
    RUN_TEST(test_routine_receive_with_nothing_waiting_gives_the_last_character_again);
    RUN_TEST(test_routine_unknown_command_returns_40);
    RUN_TEST(test_routine_ends_on_a_reset_and_the_next_command_is_served);
    RUN_TEST(test_routine_opens_the_line_at_17_and_closes_it_at_1b);
    RUN_TEST(test_routine_closes_the_line_when_left_by_1c_an_unknown_command_or_a_reset);
    RUN_TEST(test_routine_is_idle_only_while_it_waits_for_its_next_call);
    RUN_TEST(test_routine_without_17_never_opens_the_line);
    RUN_TEST(test_set_rate_opens_the_line);
    RUN_TEST(test_unknown_code_is_not_taken_for_the_routine);
    RUN_TEST(test_real_routine_from_telesoftware_basicsv4_is_recognised_and_run);
    RUN_TEST(test_real_routine_from_microviewdata_display_is_recognised_and_run);
    return UNITY_END();
}
