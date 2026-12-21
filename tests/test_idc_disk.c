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
#include <string.h>

#include "core/idc.h"
#include "support/fake480z.h"
#include "unity.h"

/*
 * Two in-memory discs shaped like the RM 480Z system disc: 40 cylinders, two sides, track 0 FM 16 x 128,
 * the rest MFM 9 x 512. Every data byte says where it is: drive, cylinder, side, sector and offset.
 * A test can make a disc an 8-inch one instead (shape): 77 cylinders of 26 sectors, track 0 FM 26 x 128 and the
 * rest MFM 26 x 256, or FM 26 x 128 throughout. Their sectors are laid down in ID order, so any skew is the IDC's.
 *
 * A track is made from that pattern when it is needed, and only the tracks a test changes (directly, or
 * through f_save) are kept, so the fixture fits in the Pico 2's RAM: these tests run there too
 * (tests/pico/). No test changes more than a few tracks.
 */
#define CYLS        40u
#define CYLS_8IN    77u
#define KEPT_TRACKS 8u
typedef enum { SHAPE_RM, SHAPE_8IN_DD, SHAPE_8IN_SD } shape_t;
static shape_t shape[IDC_PHYS_DRIVES];
static bool eight_inch_image[IDC_PHYS_DRIVES]; /* what the drives' eight_inch() says */
static unsigned cyls_of(unsigned drv) {
    return shape[drv] == SHAPE_RM ? CYLS : CYLS_8IN;
}
static disk_track_t kept[KEPT_TRACKS];
static unsigned kept_where[KEPT_TRACKS][3]; /* drive, cylinder, side of kept[i] */
static unsigned nkept;
static bool present[IDC_PHYS_DRIVES], read_only[IDC_PHYS_DRIVES];
static uint32_t rot; /* the rotational position the tests choose */
static unsigned saves;
static size_t card_work_at[8]; /* how far through the script the unit was at each load and save */
static unsigned n_card_work;
static void note_card_work(void);

static uint8_t pattern(unsigned drv, unsigned c, unsigned s, unsigned r, unsigned k) {
    return (uint8_t)(drv * 101u + c * 7u + s * 50u + r * 13u + k);
}

static void make_track(disk_track_t *t, unsigned drv, unsigned c, unsigned s) {
    disk_track_clear(t, (uint8_t)c, (uint8_t)s);
    bool fm = c == 0 || shape[drv] == SHAPE_8IN_SD;
    bool eight = shape[drv] != SHAPE_RM;
    t->fm = fm;
    t->rate_kbps = (uint16_t)((fm ? 125 : 250) * (eight ? 2 : 1));
    unsigned n = eight ? 26 : fm ? 16 : 9, size = fm ? 128 : eight ? 256 : 512;
    for (unsigned i = 0; i < n; i++) {
        uint8_t buf[512];
        for (unsigned k = 0; k < size; k++)
            buf[k] = pattern(drv, c, s, i + 1, k);
        disk_sector_t sec = {.c = (uint8_t)c,
                             .h = 0,
                             .r = (uint8_t)(i + 1),
                             .n = fm      ? 0
                                  : eight ? 1
                                          : 2,
                             .size = (uint16_t)size,
                             .pos = i * DISK_CELLS_PER_REV / n};
        TEST_ASSERT_EQUAL(DISK_OK, disk_track_add(t, &sec, buf));
    }
}

static disk_track_t *find_kept(unsigned drv, unsigned c, unsigned s) {
    for (unsigned i = 0; i < nkept; i++) {
        if (kept_where[i][0] == drv && kept_where[i][1] == c && kept_where[i][2] == s) return &kept[i];
    }
    return NULL;
}

/* The disc's track: kept from now on, so a test can change it and see what the commands did to it. */
static disk_track_t *disc(unsigned drv, unsigned c, unsigned s) {
    TEST_ASSERT_TRUE(drv < IDC_PHYS_DRIVES && c < cyls_of(drv) && s < 2);
    disk_track_t *t = find_kept(drv, c, s);
    if (t) return t;
    TEST_ASSERT_TRUE_MESSAGE(nkept < KEPT_TRACKS, "fixture: the test changes more tracks than KEPT_TRACKS");
    kept_where[nkept][0] = drv;
    kept_where[nkept][1] = c;
    kept_where[nkept][2] = s;
    t = &kept[nkept++];
    make_track(t, drv, c, s);
    return t;
}

static bool f_present(void *ctx, unsigned drv) {
    (void)ctx;
    return present[drv];
}
static unsigned f_cyls(void *ctx, unsigned drv) {
    (void)ctx;
    return cyls_of(drv);
}
static disk_status_t f_load(void *ctx, unsigned drv, unsigned c, unsigned s, disk_track_t *t) {
    (void)ctx;
    note_card_work();
    if (c >= cyls_of(drv)) { /* past the disc's last cylinder: blank, as the image backends load it */
        disk_track_clear(t, (uint8_t)c, (uint8_t)s);
        return DISK_OK;
    }
    const disk_track_t *k = find_kept(drv, c, s);
    if (k) {
        memcpy(t, k, sizeof *t);
    } else {
        make_track(t, drv, c, s);
    }
    return DISK_OK;
}
static disk_status_t f_save(void *ctx, unsigned drv, const disk_track_t *t) {
    (void)ctx;
    note_card_work();
    if (read_only[drv]) return DISK_ERR_READ_ONLY;
    memcpy(disc(drv, t->cyl, t->side), t, sizeof *t);
    saves++;
    return DISK_OK;
}
static uint32_t f_position(void *ctx, unsigned drv) {
    (void)ctx;
    (void)drv;
    return rot;
}

static bool f_eight_inch(void *ctx, unsigned drv) {
    (void)ctx;
    return eight_inch_image[drv];
}

static const idc_drives_t drives = {NULL, f_present, f_cyls, f_load, f_save, f_position, f_eight_inch};
static fake480z_t f;
static idc_t d;
static fake_in_t script[2048];
static idc_drive_type_t type_a; /* drive A's type for run() */

static void note_card_work(void) {
    if (n_card_work < sizeof card_work_at / sizeof card_work_at[0]) card_work_at[n_card_work] = f.pos;
    n_card_work++;
}

void setUp(void) {
    nkept = 0;
    present[0] = present[1] = true;
    shape[0] = shape[1] = SHAPE_RM;
    eight_inch_image[0] = eight_inch_image[1] = false;
    read_only[0] = read_only[1] = false;
    rot = 0;
    saves = 0;
    n_card_work = 0;
    type_a = IDC_DRIVE_FOLLOW_IMAGE;
}
void tearDown(void) {}

static void run(size_t n) {
    fake480z_init(&f, script, n);
    idc_init(&d, &f.io, NULL, 0);
    idc_set_drives(&d, &drives);
    idc_set_drive_type(&d, 0, type_a);
    idc_run(&d);
}

static size_t cmd(size_t at, uint8_t c, uint8_t a, uint8_t b, uint8_t e) {
    script[at++] = (fake_in_t)FB(c);
    script[at++] = (fake_in_t)FB(a);
    script[at++] = (fake_in_t)FB(b);
    script[at++] = (fake_in_t)FB(e);
    return at;
}

static void expect_record(size_t at, unsigned drv, unsigned c, unsigned s, unsigned sector, unsigned offset) {
    for (unsigned k = 0; k < 128; k++) {
        TEST_ASSERT_EQUAL_HEX8_MESSAGE(pattern(drv, c, s, sector, offset + k), f.out[at + k], "record byte");
    }
}

static void test_login_ready_and_not_ready(void) {
    present[1] = false;
    size_t n = 0;
    script[n++] = (fake_in_t)FB(0x01);
    script[n++] = (fake_in_t)FB(0x00); /* drive A */
    script[n++] = (fake_in_t)FB(0x01);
    script[n++] = (fake_in_t)FB(0x01); /* drive B: raw 01 is drive 1 side 0 */
    run(n);
    const uint8_t want[] = {0x00, 0x00, 0x00, 0x00, IDC_STATUS_NOT_READY};
    TEST_ASSERT_EQUAL_size_t(sizeof want, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
}

static void test_read_mfm_record_maps_to_sector_and_offset(void) {
    /* record 7: logical sector 1, which the 2:1 skew puts at ID 6 [IDC3 09c7; MAME boot trace], bytes 256-383 */
    size_t n = cmd(0, 0x02, 0x20, 5, 7);
    script[n++] = (fake_in_t)FB(0x00); /* ack */
    run(n);
    TEST_ASSERT_EQUAL_size_t(3 + 128, f.nout);
    TEST_ASSERT_EQUAL_HEX8(0x00, f.out[0]); /* accept */
    TEST_ASSERT_EQUAL_HEX8(0x00, f.out[1]); /* status */
    TEST_ASSERT_EQUAL_HEX8(0x00, f.out[2]); /* result */
    expect_record(3, 0, 5, 0, 6, 256);
}

static void test_read_side_1_and_fm_track_0(void) {
    size_t n = cmd(0, 0x02, 0x22, 30, 36); /* side 1: raw 22 -> 21; last record: logical sector 8 = ID 5, offset 384 */
    script[n++] = (fake_in_t)FB(0x00);
    n = cmd(n, 0x02, 0x00, 0, 16); /* FM track 0, record 16 = sector 16 */
    script[n++] = (fake_in_t)FB(0x00);
    run(n);
    TEST_ASSERT_EQUAL_size_t(2 * (3 + 128), f.nout);
    expect_record(3, 0, 30, 1, 5, 384);
    expect_record(3 + 128 + 3, 0, 0, 0, 16, 0);
}

static void test_cpm_drives_c_and_d_are_the_second_sides_of_drives_a_and_b(void) {
    /* Each side is a CP/M drive: the 480Z's low two bits are A: 00, B: 01, C: 10, D: 11, which the IDC's parity swap
     * makes drive 0 side 0, drive 1 side 0, drive 0 side 1, drive 1 side 1 (Link 480Z Disc System User Guide,
     * pp. 5.5-5.7; docs/protocol.md "The drive byte"). Each side has its own FM track 0. */
    size_t n = cmd(0, 0x02, 0x02, 0, 5); /* C:, track 0 FM, record 5 = sector 5 */
    script[n++] = (fake_in_t)FB(0x00);
    n = cmd(n, 0x02, 0x03, 0, 16); /* D:, track 0 FM, record 16 = sector 16 */
    script[n++] = (fake_in_t)FB(0x00);
    n = cmd(n, 0x02, 0x23, 7, 7); /* D:, track 7 MFM, record 7: logical sector 1 = ID 6, offset 256 */
    script[n++] = (fake_in_t)FB(0x00);
    n = cmd(n, 0x02, 0x21, 7, 7); /* B: the same record on the first side */
    script[n++] = (fake_in_t)FB(0x00);
    run(n);
    TEST_ASSERT_EQUAL_size_t(4 * (3 + 128), f.nout);
    expect_record(3, 0, 0, 1, 5, 0);
    expect_record(3 + 131, 1, 0, 1, 16, 0);
    expect_record(3 + 2 * 131, 1, 7, 1, 6, 256);
    expect_record(3 + 3 * 131, 1, 7, 0, 6, 256);
}

static void test_wrong_density_is_record_not_found(void) {
    cmd(0, 0x02, 0x20, 0, 1); /* MFM asked of the FM track 0 */
    run(4);
    const uint8_t want[] = {0x00, 0x00, IDC_STATUS_NOT_FOUND};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, 3);
    TEST_ASSERT_EQUAL_size_t(3, f.nout);
}

static void test_bad_track_record_and_drive(void) {
    present[1] = false;
    size_t n = cmd(0, 0x02, 0x20, 40, 1); /* track 40 of 40 */
    n = cmd(n, 0x02, 0x20, 5, 0);         /* record 0 */
    n = cmd(n, 0x02, 0x20, 5, 37);        /* record 37 of 36 */
    n = cmd(n, 0x02, 0x21, 5, 1);         /* drive B, absent */
    run(n);
    const uint8_t want[] = {0x00, 0x20, 0x00, 0x20, 0x00, 0x20, 0x00, IDC_STATUS_NOT_READY};
    TEST_ASSERT_EQUAL_size_t(sizeof want, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
}

static void test_an_80_track_drive_takes_tracks_past_a_40_track_disc(void) {
    /* The IDC's limit is the drive's: 50h tracks once it has found an 80-track drive [IDC3 028b, 0f14]. In
     * MAME, FORMAT's quad density formats tracks 28h-4Fh of a 40-track image. Track 4F reads as blank (10);
     * 50 is out of range (20). */
    type_a = IDC_DRIVE_80_TRACK;
    size_t n = cmd(0, 0x02, 0x20, 0x4F, 1);
    n = cmd(n, 0x02, 0x20, 0x50, 1);
    run(n);
    const uint8_t want[] = {0x00, 0x00, IDC_STATUS_NOT_FOUND, 0x00, IDC_STATUS_BAD_PARAM};
    TEST_ASSERT_EQUAL_size_t(sizeof want, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
}

static void test_write_goes_to_the_cache_and_reaches_the_disc_on_flush(void) {
    size_t n = cmd(0, 0x04, 0x20, 9, 6); /* logical sector 1 = ID 6 (index 5), offset 128 */
    uint8_t rec[128];
    memset(rec, 0xAB, sizeof rec);
    n = fake_bytes(script, n, rec, 128);
    n = cmd(n, 0x02, 0x20, 9, 6); /* read it back (from the cache) */
    script[n++] = (fake_in_t)FB(0x00);
    run(n);
    TEST_ASSERT_EQUAL_HEX8(0x00, f.out[2]); /* block ack */
    TEST_ASSERT_EQUAL_HEX8(0x00, f.out[3]); /* write result */
    TEST_ASSERT_EQUAL_HEX8(0xAB, f.out[4 + 3]);
    TEST_ASSERT_EQUAL_UINT(0, saves); /* not yet on the disc */
    TEST_ASSERT_EQUAL_HEX8(pattern(0, 9, 0, 6, 128), disc(0, 9, 0)->data[disc(0, 9, 0)->secs[5].data_off + 128]);

    /* flush (08 20, as CP/M sends it) */
    script[0] = (fake_in_t)FB(0x08);
    script[1] = (fake_in_t)FB(0x20);
    fake480z_init(&f, script, 2);
    idc_run(&d);
    const uint8_t want[] = {0x00, 0x00, 0x00};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, 3);
    TEST_ASSERT_EQUAL_UINT(1, saves);
    const disk_track_t *t = disc(0, 9, 0);
    TEST_ASSERT_EQUAL_HEX8(0xAB, t->data[t->secs[5].data_off + 128]);
    TEST_ASSERT_EQUAL_HEX8(pattern(0, 9, 0, 6, 0), t->data[t->secs[5].data_off]); /* rest of the sector kept */
    TEST_ASSERT_EQUAL_HEX8(pattern(0, 9, 0, 6, 300), t->data[t->secs[5].data_off + 300]);
}

static void test_moving_to_another_track_writes_the_changed_one_back(void) {
    size_t n = cmd(0, 0x04, 0x20, 9, 1);
    uint8_t rec[128];
    memset(rec, 0x11, sizeof rec);
    n = fake_bytes(script, n, rec, 128);
    n = cmd(n, 0x02, 0x20, 10, 1);
    script[n++] = (fake_in_t)FB(0x00);
    run(n);
    TEST_ASSERT_EQUAL_UINT(1, saves);
    TEST_ASSERT_EQUAL_HEX8(0x11, disc(0, 9, 0)->data[disc(0, 9, 0)->secs[0].data_off]);
}

/*
 * The real 480Z sends a record's 128 bytes straight after the unit accepts the parameters, without waiting for
 * the unit's CTS, so card work between the two overflows the Pico's 32-byte FIFO and loses most of the record
 * (issue #1: 12.6 ms writing back track 37 and loading track 38, measured on the link, 2026-11-28). The record
 * has to be in before the card is touched.
 */
static void test_a_write_takes_its_record_before_any_card_work(void) {
    uint8_t rec[128];
    memset(rec, 0x5A, sizeof rec);
    size_t n = cmd(0, 0x04, 0x20, 9, 1);
    n = fake_bytes(script, n, rec, 128); /* track 9 cached, and changed */
    size_t second = cmd(n, 0x04, 0x20, 10, 1);
    n = fake_bytes(script, second, rec, 128); /* track 9 written back, track 10 loaded */
    run(n);
    TEST_ASSERT_EQUAL_UINT(3, n_card_work); /* load 9; save 9, load 10 */
    TEST_ASSERT_EQUAL_UINT_MESSAGE(4 + 128, card_work_at[0], "load of track 9 before its record was in");
    TEST_ASSERT_EQUAL_UINT_MESSAGE(n, card_work_at[1], "save of track 9 before the second record was in");
    TEST_ASSERT_EQUAL_UINT_MESSAGE(n, card_work_at[2], "load of track 10 before its record was in");
    const uint8_t want[] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
    TEST_ASSERT_EQUAL_UINT(sizeof want, f.nout);
}

static void test_write_protected_disc_reports_41_on_flush(void) {
    read_only[0] = true;
    size_t n = cmd(0, 0x04, 0x20, 9, 1);
    uint8_t rec[128];
    memset(rec, 0x22, sizeof rec);
    n = fake_bytes(script, n, rec, 128);
    script[n++] = (fake_in_t)FB(0x08);
    script[n++] = (fake_in_t)FB(0x20);
    run(n);
    /* accept, status, block ack, result, then flush: accept, status, result 41: write protect, with bit 0 for
     * an error writing the cache back [IDC3 109f; MAME trace write_protect: <08 >00 <21 >00 >41] */
    const uint8_t want[] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, IDC_STATUS_WRITE_PROTECT | IDC_STATUS_WRITE_BACK};
    TEST_ASSERT_EQUAL_size_t(sizeof want, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
}

static void test_a_failed_write_back_loses_the_change(void) {
    /* The IDC marks the buffer clean even when writing it fails [IDC3 1198]; the MAME trace write_protect then
     * reads the disc's own data back. */
    read_only[0] = true;
    size_t n = cmd(0, 0x04, 0x20, 9, 1);
    uint8_t rec[128];
    memset(rec, 0x22, sizeof rec);
    n = fake_bytes(script, n, rec, 128);
    script[n++] = (fake_in_t)FB(0x08);
    script[n++] = (fake_in_t)FB(0x20);
    script[n++] = (fake_in_t)FB(0x08); /* nothing is left to write: 00 */
    script[n++] = (fake_in_t)FB(0x20);
    n = cmd(n, 0x02, 0x20, 9, 1);
    script[n++] = (fake_in_t)FB(0x00);
    run(n);
    const uint8_t want[] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, IDC_STATUS_WRITE_PROTECT | IDC_STATUS_WRITE_BACK,
                            0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    TEST_ASSERT_EQUAL_size_t(sizeof want + 128, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
    expect_record(sizeof want, 0, 9, 0, 1, 0);
}

static void test_a_write_back_error_on_a_track_change_is_the_reads_result(void) {
    /* A read needing the buffer writes the old sector back first [IDC3 10ba -> 10c5]; that happens after the
     * parameter status is sent [IDC3 0f2e], so the error, with bit 0 [109f], is the result [0b36]. */
    read_only[0] = true;
    size_t n = cmd(0, 0x04, 0x20, 9, 1);
    uint8_t rec[128];
    memset(rec, 0x33, sizeof rec);
    n = fake_bytes(script, n, rec, 128);
    n = cmd(n, 0x02, 0x20, 10, 1);
    run(n);
    const uint8_t want[] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, IDC_STATUS_WRITE_PROTECT | IDC_STATUS_WRITE_BACK};
    TEST_ASSERT_EQUAL_size_t(sizeof want, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
}

/* Writes records first..last of a track (MFM, drive A), each 128 bytes of fill. */
static size_t write_records(size_t n, uint8_t track, uint8_t first, uint8_t last, uint8_t fill) {
    uint8_t rec[128];
    memset(rec, fill, sizeof rec);
    for (unsigned r = first; r <= last; r++) {
        n = cmd(n, 0x04, 0x20, track, (uint8_t)r);
        n = fake_bytes(script, n, rec, 128);
    }
    return n;
}

static void test_a_write_completing_a_sector_writes_it_at_once(void) {
    /* The fourth record of a 512-byte buffer makes the IDC write the sector there and then [IDC3 10a6-10b2 ->
     * 1170]; the MAME traces show the delay of the physical write after the fourth 04 of a SAVE. */
    size_t n = write_records(0, 9, 1, 4, 0x5A); /* logical sector 0 = ID 1 */
    run(n);
    TEST_ASSERT_EQUAL_size_t(4 * 4, f.nout);
    for (unsigned i = 0; i < 16; i++)
        TEST_ASSERT_EQUAL_HEX8(0x00, f.out[i]);
    TEST_ASSERT_EQUAL_UINT(1, saves);
    const disk_track_t *t = disc(0, 9, 0);
    TEST_ASSERT_EQUAL_HEX8(0x5A, t->data[t->secs[0].data_off + 511]);
}

static void test_a_write_completing_a_sector_on_a_protected_disc_is_40(void) {
    /* The error of that write is the 04's own result, without the write-back bit [IDC3 1170 -> 0b53 0eb0]. */
    read_only[0] = true;
    size_t n = write_records(0, 9, 1, 4, 0x5A);
    script[n++] = (fake_in_t)FB(0x08); /* nothing is left to write */
    script[n++] = (fake_in_t)FB(0x20);
    run(n);
    const uint8_t want[] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, IDC_STATUS_WRITE_PROTECT,
                            0x00, 0x00, 0x00};
    TEST_ASSERT_EQUAL_size_t(sizeof want, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
}

static void test_a_write_to_a_missing_sector_fails_when_the_sector_is_complete(void) {
    /* MAME trace (system disc with cylinder 33 side 0 sector 4 removed, SAVE 2): <04 ... 21 19..1B> each 00 00,
     * then the fourth, 21 1C, answers 00 (block) and 10. */
    disc(0, 9, 0)->secs[0].r = 0x55; /* no sector 1 */
    size_t n = write_records(0, 9, 1, 4, 0x5A);
    run(n);
    const uint8_t want[] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, IDC_STATUS_NOT_FOUND};
    TEST_ASSERT_EQUAL_size_t(sizeof want, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
    TEST_ASSERT_EQUAL_UINT(0, saves);
}

static void test_a_partial_write_to_a_missing_sector_fails_on_flush_with_bit_0(void) {
    /* Writing back a part-written buffer reads the sector first [IDC3 112a -> 1137]; that fails, and 08 adds
     * bit 0 [1088 -> 109f]. */
    disc(0, 9, 0)->secs[0].r = 0x55;
    size_t n = write_records(0, 9, 1, 2, 0x5A);
    script[n++] = (fake_in_t)FB(0x08);
    script[n++] = (fake_in_t)FB(0x20);
    run(n);
    const uint8_t want[] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, IDC_STATUS_NOT_FOUND | IDC_STATUS_WRITE_BACK};
    TEST_ASSERT_EQUAL_size_t(sizeof want, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
}

/* Makes drive A's cylinder c side 0 an MFM track of 16 x 256-byte sectors, IDs 1-16 (a format other than RM's), with
 * the fixture's pattern for data. */
static void make_short_sectors(unsigned c) {
    disk_track_t *t = disc(0, c, 0);
    disk_track_clear(t, (uint8_t)c, 0);
    t->fm = false;
    t->rate_kbps = 250;
    for (unsigned i = 0; i < 16; i++) {
        uint8_t buf[256];
        for (unsigned k = 0; k < sizeof buf; k++)
            buf[k] = pattern(0, c, 0, i + 1, k);
        disk_sector_t sec = {
            .c = (uint8_t)c, .h = 0, .r = (uint8_t)(i + 1), .n = 1, .size = 256, .pos = i * DISK_CELLS_PER_REV / 16};
        TEST_ASSERT_EQUAL(DISK_OK, disk_track_add(t, &sec, buf));
    }
}

static void test_a_record_past_the_end_of_a_short_sector_reads_as_not_found(void) {
    /* MFM record 3 is bytes 256-383 of logical sector 0, ID 1 ("Parameter bytes"): past a 256-byte sector's end.
     * Record 2, bytes 128-255, is inside it. */
    make_short_sectors(9);
    size_t n = cmd(0, 0x02, 0x20, 9, 3);
    n = cmd(n, 0x02, 0x20, 9, 2);
    script[n++] = (fake_in_t)FB(0x00); /* ack */
    run(n);
    TEST_ASSERT_EQUAL_size_t(3 + 3 + 128, f.nout);
    const uint8_t want[] = {0x00, 0x00, IDC_STATUS_NOT_FOUND, 0x00, 0x00, 0x00};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
    expect_record(6, 0, 9, 0, 1, 128);
}

static void test_a_write_past_the_end_of_a_short_sector_fails_and_leaves_the_track_whole(void) {
    /* Records 3 and 4 don't fit in ID 1, so its buffer fails as a missing sector's does when the fourth completes it
     * (test_a_write_to_a_missing_sector_fails_when_the_sector_is_complete). Nothing past the sector changes. */
    make_short_sectors(9);
    size_t n = write_records(0, 9, 1, 4, 0x5A);
    script[n++] = (fake_in_t)FB(0x08);
    script[n++] = (fake_in_t)FB(0x20);
    run(n);
    TEST_ASSERT_EQUAL_size_t(16 + 3, f.nout);
    TEST_ASSERT_EQUAL_HEX8(IDC_STATUS_NOT_FOUND, f.out[15]);
    const disk_track_t *t = disc(0, 9, 0);
    for (unsigned i = 1; i < t->count; i++) {
        for (unsigned k = 0; k < 256; k++)
            TEST_ASSERT_EQUAL_HEX8(pattern(0, 9, 0, i + 1, k), t->data[t->secs[i].data_off + k]);
    }
}

static void test_drive_map_from_05_swaps_drives(void) {
    size_t n = 0;
    script[n++] = (fake_in_t)FB(0x05);
    script[n++] = (fake_in_t)FB(0x01); /* raw 01 -> 02: logical 0/1 <-> 2/3, i.e. drive A <-> drive B */
    n = cmd(n, 0x02, 0x20, 5, 1);
    script[n++] = (fake_in_t)FB(0x00);
    run(n);
    expect_record(2 + 3, 1, 5, 0, 1, 0); /* drive B's data */
}

static void test_duplicate_ids_are_chosen_by_rotation(void) {
    disk_track_t *t = disc(0, 2, 0);      /* 4MATION style: a second sector 8 on cylinder 2 */
    t->secs[3].r = 8;                     /* sector 4 becomes another 8, at 3/9 of a turn */
    size_t n = cmd(0, 0x02, 0x20, 2, 21); /* record 21: logical sector 5 = ID 8, offset 0 */
    script[n++] = (fake_in_t)FB(0x00);
    rot = 0; /* the renumbered sector (3/9 of a turn) comes round before the real 8 (7/9) */
    run(n);
    expect_record(3, 0, 2, 0, 4, 0);
    rot = t->secs[3].pos + 1; /* just past it: the next sector numbered 8 is the original */
    fake480z_init(&f, script, n);
    idc_init(&d, &f.io, NULL, 0);
    idc_set_drives(&d, &drives);
    idc_set_drive_type(&d, 0, type_a);
    idc_run(&d);
    expect_record(3, 0, 2, 0, 8, 0);
}

static void test_crc_error_sector_reads_as_08(void) {
    disc(0, 7, 1)->secs[4].flags = DISK_SEC_CRC_ERROR;
    cmd(0, 0x02, 0x22, 7, 33); /* record 33: logical sector 8 = ID 5 */
    run(4);
    const uint8_t want[] = {0x00, 0x00, IDC_STATUS_CRC};
    TEST_ASSERT_EQUAL_size_t(3, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, 3);
}

static void test_read_by_id_sends_the_block_count_then_each_block(void) {
    size_t n = cmd(0, 0x0E, 0x20, 1, 5); /* as the 4MATION loader: cylinder 1, sector 5 */
    for (int i = 0; i < 4; i++)
        script[n++] = (fake_in_t)FB(0x00);
    run(n);
    /* trace: <0E >00 <20 01 05 >00 >00 04 [4 x (128 <00)] */
    TEST_ASSERT_EQUAL_size_t(4 + 4 * 128, f.nout);
    const uint8_t head[] = {0x00, 0x00, 0x00, 0x04};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(head, f.out, 4);
    for (unsigned b = 0; b < 4; b++)
        expect_record(4 + b * 128, 0, 1, 0, 5, b * 128);
}

static void test_read_by_id_of_a_missing_sector_is_10(void) {
    cmd(0, 0x0E, 0x20, 1, 12); /* no sector 12 on a 9-sector track (12 is within the 36 the IDC allows) */
    run(4);
    const uint8_t want[] = {0x00, 0x00, IDC_STATUS_NOT_FOUND};
    TEST_ASSERT_EQUAL_size_t(3, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, 3);
}

static void test_write_by_id_writes_at_once(void) {
    size_t n = cmd(0, 0x0F, 0x00, 0, 1); /* as FORMAT writes the boot sector: FM track 0, sector 1 */
    uint8_t rec[128];
    memset(rec, 0x3C, sizeof rec);
    n = fake_bytes(script, n, rec, 128);
    run(n);
    /* trace: <0F >00 <01 00 01 >00 01 <[128] ... then the block ack and the result */
    const uint8_t want[] = {0x00, 0x00, 0x01, 0x00, 0x00};
    TEST_ASSERT_EQUAL_size_t(sizeof want, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
    TEST_ASSERT_EQUAL_UINT(1, saves);
    TEST_ASSERT_EQUAL_HEX8(0x3C, disc(0, 0, 0)->data[disc(0, 0, 0)->secs[0].data_off + 127]);
}

static void test_write_by_id_to_a_protected_disc_is_40(void) {
    read_only[0] = true;
    size_t n = cmd(0, 0x10, 0x20, 4, 2);
    uint8_t rec[128];
    memset(rec, 0x55, sizeof rec);
    for (int b = 0; b < 4; b++)
        n = fake_bytes(script, n, rec, 128);
    run(n);
    const uint8_t want[] = {0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, IDC_STATUS_WRITE_PROTECT};
    TEST_ASSERT_EQUAL_size_t(sizeof want, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
}

static void test_format_lays_down_a_fresh_track_in_the_given_order(void) {
    const uint8_t ids[9] = {1, 6, 2, 7, 3, 8, 4, 9, 5};
    size_t n = cmd(0, 0x0C, 0x22, 7, 9); /* side 1, MFM, 9 sectors */
    for (int i = 0; i < 9; i++)
        script[n++] = (fake_in_t)FB(ids[i]);
    run(n);
    const uint8_t want[] = {0x00, 0x00, 0x00};
    TEST_ASSERT_EQUAL_size_t(sizeof want, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
    const disk_track_t *t = disc(0, 7, 1);
    TEST_ASSERT_FALSE(t->fm);
    TEST_ASSERT_EQUAL_UINT8(9, t->count);
    for (unsigned i = 0; i < 9; i++) {
        TEST_ASSERT_EQUAL_HEX8(ids[i], t->secs[i].r);
        TEST_ASSERT_EQUAL_UINT8(7, t->secs[i].c);
        TEST_ASSERT_EQUAL_UINT8(0, t->secs[i].h); /* RM's IDC records head 0 on side 1 */
        TEST_ASSERT_EQUAL_UINT16(512, t->secs[i].size);
        TEST_ASSERT_EQUAL_HEX8(0xE5, t->data[t->secs[i].data_off + 511]);
    }
}

/*
 * The IDC's own track layout [IDC3 0409, template 08a1]: 80 x 4E, 12 x 00, 3 x C2, index mark, 50 x 4E
 * (146 bytes), then per sector 12 x 00, 3 x A1, ID mark, ID, CRC, 22 x 4E, 12 x 00, 3 x A1, data mark,
 * 512 bytes, CRC, 80 x 4E (654 bytes). Positions are of the ID mark, 15 bytes in; 16 cells per MFM byte.
 */
static void test_format_spaces_mfm_sectors_as_the_idc_writes_them(void) {
    size_t n = cmd(0, 0x0C, 0x20, 5, 9);
    for (int i = 0; i < 9; i++)
        script[n++] = (fake_in_t)FB(i + 1);
    run(n);
    const disk_track_t *t = disc(0, 5, 0);
    TEST_ASSERT_EQUAL_UINT8(9, t->count);
    for (unsigned i = 0; i < 9; i++)
        TEST_ASSERT_EQUAL_UINT32((146u + 15u + 654u * i) * 16u, t->secs[i].pos);
}

/*
 * [IDC3 036d, template 085b]: 40 x FF, 6 x 00, index mark, 26 x FF (73 bytes), then per sector 6 x 00,
 * ID mark, ID, CRC, 11 x FF, 6 x 00, data mark, 128 bytes, CRC, 27 x FF (188 bytes). The ID mark is 6
 * bytes in; 32 cells per FM byte.
 */
static void test_format_spaces_fm_sectors_as_the_idc_writes_them(void) {
    size_t n = cmd(0, 0x0C, 0x00, 0, 16);
    for (int i = 0; i < 16; i++)
        script[n++] = (fake_in_t)FB(i + 1);
    run(n);
    const uint8_t want[] = {0x00, 0x00, 0x00};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
    const disk_track_t *t = disc(0, 0, 0);
    TEST_ASSERT_TRUE(t->fm);
    TEST_ASSERT_EQUAL_UINT8(16, t->count);
    for (unsigned i = 0; i < 16; i++)
        TEST_ASSERT_EQUAL_UINT32((73u + 6u + 188u * i) * 32u, t->secs[i].pos);
}

static void test_format_with_the_wrong_sector_count_is_20_and_takes_no_ids(void) {
    size_t n = cmd(0, 0x0C, 0x00, 0, 10); /* FM wants 16 */
    script[n++] = (fake_in_t)FB(0x11);    /* the next command: version */
    run(n);
    const uint8_t want[] = {0x00, 0x20, 0x00, 0x31};
    TEST_ASSERT_EQUAL_size_t(sizeof want, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
}

static void test_verify_finds_odd_ids_and_reports_a_missing_one(void) {
    /* 4MATION cylinder 3: arbitrary IDs, two 29s */
    const uint8_t odd[9] = {0xA6, 0x67, 0x32, 0x09, 0x41, 0x29, 0x29, 0x1D, 0x2A};
    disk_track_t *t = disc(0, 3, 0);
    for (unsigned i = 0; i < 9; i++)
        t->secs[i].r = odd[i];
    size_t n = cmd(0, 0x0D, 0x20, 3, 9);
    for (int i = 0; i < 9; i++)
        script[n++] = (fake_in_t)FB(odd[i]);
    n = cmd(n, 0x0D, 0x20, 3, 9);
    for (int i = 0; i < 9; i++)
        script[n++] = (fake_in_t)FB(i == 4 ? 0x01 : odd[i]); /* 01 isn't there */
    run(n);
    const uint8_t want[] = {0x00, 0x00, 0x00, 0x00, 0x00, IDC_STATUS_NOT_FOUND};
    TEST_ASSERT_EQUAL_size_t(sizeof want, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
}

static void test_probe_reports_density_and_drive_type(void) {
    present[1] = false;
    size_t n = 0;
    script[n++] = (fake_in_t)FB(0x06);
    script[n++] = (fake_in_t)FB(0x00);
    script[n++] = (fake_in_t)FB(0x06);
    script[n++] = (fake_in_t)FB(0x01);
    run(n);
    /* A 40-track MFM disc in an image-shaped (40-track) drive: parameters 00, result 00 (the IDC sends FEA3
     * again once the ID is read [IDC3 0c52]), format 02. Drive B empty: 80, with no result byte. */
    const uint8_t want[] = {0x00, 0x00, 0x00, IDC_PROBE_MFM, 0x00, IDC_STATUS_NOT_READY};
    TEST_ASSERT_EQUAL_size_t(sizeof want, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
}

static void test_probe_of_a_40_track_disc_in_an_80_track_drive_is_0a(void) {
    type_a = IDC_DRIVE_80_TRACK; /* MAME's drives are 80-track (525qd): its boot trace answers 00 00 0A */
    size_t n = 0;
    script[n++] = (fake_in_t)FB(0x06);
    script[n++] = (fake_in_t)FB(0x00);
    run(n);
    const uint8_t want[] = {0x00, 0x00, 0x00, IDC_PROBE_QD_DRIVE | IDC_PROBE_MFM};
    TEST_ASSERT_EQUAL_size_t(sizeof want, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
}

static void test_mfm_records_follow_the_2_to_1_skew(void) {
    /* IDC3 table 09c7: logical sectors 0-8 are IDs 1 6 2 7 3 8 4 9 5 */
    const uint8_t ids[9] = {1, 6, 2, 7, 3, 8, 4, 9, 5};
    size_t n = 0;
    for (unsigned k = 0; k < 9; k++) {
        n = cmd(n, 0x02, 0x20, 12, (uint8_t)(k * 4 + 2)); /* the second record of each logical sector */
        script[n++] = (fake_in_t)FB(0x00);
    }
    run(n);
    TEST_ASSERT_EQUAL_size_t(9 * (3 + 128), f.nout);
    for (unsigned k = 0; k < 9; k++)
        expect_record(k * (3 + 128) + 3, 0, 12, 0, ids[k], 128);
}

static void test_record_limit_is_the_formats_not_the_tracks(void) {
    /* 4MATION cylinder 2 as the old images have it: 8 sectors, no ID 9. Records 1-36 are still valid
     * parameters [IDC3 084b, 0f2b]; those in the missing sector (logical 7: records 29-32) are not found. */
    disc(0, 2, 0)->count = 8;
    disc(0, 2, 0)->secs[7].r = 8; /* drop ID 9 (index 7), keep 8 sectors */
    size_t n = cmd(0, 0x02, 0x20, 2, 29);
    n = cmd(n, 0x02, 0x20, 2, 36); /* logical sector 8 = ID 5: there */
    script[n++] = (fake_in_t)FB(0x00);
    run(n);
    TEST_ASSERT_EQUAL_size_t(3 + 3 + 128, f.nout);
    const uint8_t want[] = {0x00, 0x00, IDC_STATUS_NOT_FOUND, 0x00, 0x00, 0x00};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
    expect_record(6, 0, 2, 0, 5, 384);
}

/* --- 8-inch drives (docs/protocol.md, "8-inch drives") -------------------------------------------- */

static void test_an_8_inch_drive_takes_77_tracks(void) {
    /* The 8-inch drive table's IY+5 is 4Dh [IDC3 0927 + 5], and an 8-inch drive is never stepped for 80 tracks
     * [IDC3 024d]: track 76 is there, 77 is out of range. */
    type_a = IDC_DRIVE_8_INCH;
    shape[0] = SHAPE_8IN_DD;
    size_t n = cmd(0, 0x02, 0x20, 76, 1);
    script[n++] = (fake_in_t)FB(0x00);
    n = cmd(n, 0x02, 0x20, 77, 1);
    run(n);
    TEST_ASSERT_EQUAL_size_t(3 + 128 + 2, f.nout);
    TEST_ASSERT_EQUAL_HEX8(0x00, f.out[2]);
    expect_record(3, 0, 76, 0, 1, 0);
    TEST_ASSERT_EQUAL_HEX8(IDC_STATUS_BAD_PARAM, f.out[3 + 128 + 1]);
}

static void test_8_inch_records_per_track_are_26_fm_and_52_mfm(void) {
    /* [IDC3 084b: 1Bh and 35h, the first record past the end; checked at 0f2b] */
    type_a = IDC_DRIVE_8_INCH;
    shape[0] = SHAPE_8IN_DD;
    size_t n = cmd(0, 0x02, 0x00, 0, 26); /* FM track 0, record 26 = sector 26 */
    script[n++] = (fake_in_t)FB(0x00);
    n = cmd(n, 0x02, 0x00, 0, 27);
    n = cmd(n, 0x02, 0x20, 3, 52); /* MFM: the last record, the second half of ID 22 [IDC3 09eb: buffer 12 = 21-22] */
    script[n++] = (fake_in_t)FB(0x00);
    n = cmd(n, 0x02, 0x20, 3, 53);
    run(n);
    TEST_ASSERT_EQUAL_size_t(2 * (3 + 128) + 2 * 2, f.nout);
    expect_record(3, 0, 0, 0, 26, 0);
    TEST_ASSERT_EQUAL_HEX8(IDC_STATUS_BAD_PARAM, f.out[131 + 1]);
    TEST_ASSERT_EQUAL_HEX8(0x00, f.out[133 + 2]);
    expect_record(133 + 3, 0, 3, 0, 22, 128);
    TEST_ASSERT_EQUAL_HEX8(IDC_STATUS_BAD_PARAM, f.out[133 + 131 + 1]);
}

static void test_8_inch_mfm_records_follow_the_pair_skew(void) {
    /* IDC3 table 09eb: buffers 0-12 hold the 256-byte sector pairs 1-2 7-8 13-14 19-20 25-26 5-6 11-12 17-18 23-24
     * 3-4 9-10 15-16 21-22; a buffer's records 1-2 are the first sector's halves, 3-4 the second's. */
    const uint8_t first[13] = {1, 7, 13, 19, 25, 5, 11, 17, 23, 3, 9, 15, 21};
    type_a = IDC_DRIVE_8_INCH;
    shape[0] = SHAPE_8IN_DD;
    size_t n = 0;
    for (unsigned k = 0; k < 13; k++) {
        n = cmd(n, 0x02, 0x20, 9, (uint8_t)(k * 4 + 2)); /* the first sector's second half */
        script[n++] = (fake_in_t)FB(0x00);
        n = cmd(n, 0x02, 0x20, 9, (uint8_t)(k * 4 + 3)); /* the second sector's first half */
        script[n++] = (fake_in_t)FB(0x00);
    }
    run(n);
    TEST_ASSERT_EQUAL_size_t(26 * (3 + 128), f.nout);
    for (unsigned k = 0; k < 13; k++) {
        expect_record((2 * k) * 131 + 3, 0, 9, 0, first[k], 128);
        expect_record((2 * k + 1) * 131 + 3, 0, 9, 0, first[k] + 1u, 0);
    }
}

static void test_8_inch_fm_records_are_their_sector_ids(void) {
    /* Off track 0 the IDC goes through 0967 and 09ab, whose composition is the identity */
    type_a = IDC_DRIVE_8_INCH;
    shape[0] = SHAPE_8IN_SD;
    const uint8_t recs[4] = {1, 2, 14, 26};
    size_t n = 0;
    for (unsigned i = 0; i < 4; i++) {
        n = cmd(n, 0x02, 0x00, 40, recs[i]);
        script[n++] = (fake_in_t)FB(0x00);
    }
    run(n);
    TEST_ASSERT_EQUAL_size_t(4 * 131, f.nout);
    for (unsigned i = 0; i < 4; i++)
        expect_record(i * 131 + 3, 0, 40, 0, recs[i], 0);
}

/* Writes records (each of 128 x fill) to drive A's track as the 480Z does, with 04, the drive byte given. */
static size_t write_list(size_t n, uint8_t drive, uint8_t track, const uint8_t *recs, unsigned count, uint8_t fill) {
    uint8_t rec[128];
    memset(rec, fill, sizeof rec);
    for (unsigned i = 0; i < count; i++) {
        n = cmd(n, 0x04, drive, track, recs[i]);
        n = fake_bytes(script, n, rec, 128);
    }
    return n;
}

static void test_8_inch_fm_buffers_fill_in_the_idc_s_order(void) {
    /* The IDC's first FM buffer off track 0 holds IDs 1 7 13 19 [IDC3 09ab; 0967 for records to slots]: those four
     * complete it, and it is written at once. Records 1-4 are in four different buffers: none is complete. */
    type_a = IDC_DRIVE_8_INCH;
    shape[0] = SHAPE_8IN_SD;
    const uint8_t buffer0[4] = {1, 7, 13, 19}, spread[4] = {2, 3, 4, 5};
    size_t n = write_list(0, 0x00, 5, spread, 4, 0x11);
    run(n);
    TEST_ASSERT_EQUAL_UINT(0, saves);
    n = write_list(0, 0x00, 5, buffer0, 4, 0x22);
    run(n);
    TEST_ASSERT_EQUAL_UINT(1, saves);
    TEST_ASSERT_EQUAL_size_t(4 * 4, f.nout);
    const disk_track_t *t = disc(0, 5, 0);
    TEST_ASSERT_EQUAL_HEX8(0x22, t->data[t->secs[18].data_off]); /* ID 19 */
    /* the second buffer is the even chain's first four, 8 14 20 26 [IDC3 09ab] */
    const uint8_t buffer1[4] = {8, 14, 20, 26};
    n = write_list(0, 0x00, 5, buffer1, 4, 0x23);
    run(n);
    TEST_ASSERT_EQUAL_UINT(2, saves);
}

static void test_the_last_8_inch_fm_buffer_is_never_complete(void) {
    /* Its slots 24 and 25 hold IDs 21 and 2 [IDC3 09ab]; 26 and 27 have no sector, and the IDC counts all four
     * [IDC3 124f, 10ad]. So it reaches the disc only with 08. */
    type_a = IDC_DRIVE_8_INCH;
    shape[0] = SHAPE_8IN_SD;
    const uint8_t last[2] = {21, 2};
    size_t n = write_list(0, 0x00, 5, last, 2, 0x33);
    script[n++] = (fake_in_t)FB(0x08);
    script[n++] = (fake_in_t)FB(0x00);
    run(n);
    TEST_ASSERT_EQUAL_size_t(2 * 4 + 3, f.nout);
    TEST_ASSERT_EQUAL_HEX8(0x00, f.out[2 * 4 + 2]);
    TEST_ASSERT_EQUAL_UINT(1, saves);
    const disk_track_t *t = disc(0, 5, 0);
    TEST_ASSERT_EQUAL_HEX8(0x33, t->data[t->secs[20].data_off]);
    TEST_ASSERT_EQUAL_HEX8(0x33, t->data[t->secs[1].data_off]);
}

static void test_an_8_inch_mfm_buffer_is_two_sectors(void) {
    /* Records 1-4: both halves of IDs 1 and 2 [IDC3 09eb], one buffer, written at once when complete */
    type_a = IDC_DRIVE_8_INCH;
    shape[0] = SHAPE_8IN_DD;
    size_t n = write_records(0, 9, 1, 4, 0x44);
    run(n);
    TEST_ASSERT_EQUAL_UINT(1, saves);
    const disk_track_t *t = disc(0, 9, 0);
    for (unsigned i = 0; i < 2; i++) {
        TEST_ASSERT_EQUAL_HEX8(0x44, t->data[t->secs[i].data_off]);
        TEST_ASSERT_EQUAL_HEX8(0x44, t->data[t->secs[i].data_off + 255]);
    }
    TEST_ASSERT_EQUAL_HEX8(pattern(0, 9, 0, 3, 0), t->data[t->secs[2].data_off]); /* ID 3 untouched */
}

static void test_probe_of_an_8_inch_drive_gives_its_size_and_density_only(void) {
    /* [IDC3 0c5a-0c71]: IY+1 & 3, bit 0 8-inch, bit 1 MFM; no side flag or 80-track bit, although the disc has
     * 77 cylinders. Drive B, FM throughout, answers 01. */
    type_a = IDC_DRIVE_8_INCH;
    shape[0] = SHAPE_8IN_DD;
    shape[1] = SHAPE_8IN_SD;
    eight_inch_image[1] = true; /* drive B follows its image */
    size_t n = 0;
    script[n++] = (fake_in_t)FB(0x06);
    script[n++] = (fake_in_t)FB(0x00);
    script[n++] = (fake_in_t)FB(0x06);
    script[n++] = (fake_in_t)FB(0x01);
    run(n);
    const uint8_t want[] = {0x00, 0x00, 0x00, IDC_PROBE_8_INCH | IDC_PROBE_MFM, 0x00, 0x00, 0x00, IDC_PROBE_8_INCH};
    TEST_ASSERT_EQUAL_size_t(sizeof want, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
}

static void test_a_drive_following_its_image_is_8_inch_only_when_the_image_says(void) {
    /* 77 cylinders alone make an 80-track drive (IDC_QD_CYLINDERS): track 79 is allowed, and 5.25" records */
    shape[0] = SHAPE_8IN_DD;
    size_t n = cmd(0, 0x02, 0x20, 79, 1);
    n = cmd(n, 0x02, 0x20, 3, 37);
    run(n);
    const uint8_t not8[] = {0x00, 0x00, IDC_STATUS_NOT_FOUND, 0x00, IDC_STATUS_BAD_PARAM};
    TEST_ASSERT_EQUAL_size_t(sizeof not8, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(not8, f.out, sizeof not8);
    /* the image says 8-inch: track 79 is out of range, and record 37 is there */
    eight_inch_image[0] = true;
    n = cmd(0, 0x02, 0x20, 79, 1);
    n = cmd(n, 0x02, 0x20, 3, 37);
    script[n++] = (fake_in_t)FB(0x00);
    run(n);
    TEST_ASSERT_EQUAL_size_t(2 + 3 + 128, f.nout);
    TEST_ASSERT_EQUAL_HEX8(IDC_STATUS_BAD_PARAM, f.out[1]);
    TEST_ASSERT_EQUAL_HEX8(0x00, f.out[4]);
    expect_record(5, 0, 3, 0, 3, 0); /* record 37: buffer 9's first record, ID 3 [IDC3 09eb] */
}

/*
 * The IDC's 8-inch layouts [IDC3 0457, template 08c8; 03c0, template 087c]. MFM: 146 bytes, then per sector 12 x 00,
 * 3 x A1, ID mark, ID, CRC, 22 x 4E, 12 x 00, 3 x A1, data mark, 256 bytes, CRC, 60 x 4E (378 bytes); the ID mark
 * 15 bytes in. FM: 73 bytes, then per sector 6 x 00, ID mark, ID, CRC, 11 x FF, 6 x 00, data mark, 128 bytes, CRC,
 * 29 x FF (190 bytes); the ID mark 6 bytes in. At 360 rpm a revolution (100000 cells) is 10416 2/3 MFM bytes at
 * 500 kbit/s, 9.6 cells a byte, or 5208 1/3 FM bytes at 250 kbit/s, 19.2 cells a byte.
 */
static void test_8_inch_format_lays_26_sectors_as_the_idc_writes_them(void) {
    type_a = IDC_DRIVE_8_INCH;
    shape[0] = SHAPE_8IN_DD;
    size_t n = cmd(0, 0x0C, 0x20, 5, 26);
    for (int i = 0; i < 26; i++)
        script[n++] = (fake_in_t)FB(i + 1);
    n = cmd(n, 0x0C, 0x00, 6, 26);
    for (int i = 0; i < 26; i++)
        script[n++] = (fake_in_t)FB(i + 1);
    run(n);
    const uint8_t want[] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    TEST_ASSERT_EQUAL_size_t(sizeof want, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
    const disk_track_t *t = disc(0, 5, 0);
    TEST_ASSERT_FALSE(t->fm);
    TEST_ASSERT_EQUAL_UINT16(500, t->rate_kbps);
    TEST_ASSERT_EQUAL_UINT8(26, t->count);
    for (unsigned i = 0; i < 26; i++) {
        TEST_ASSERT_EQUAL_UINT8(1, t->secs[i].n);
        TEST_ASSERT_EQUAL_UINT16(256, t->secs[i].size);
        TEST_ASSERT_EQUAL_HEX8(0xE5, t->data[t->secs[i].data_off + 255]);
        TEST_ASSERT_EQUAL_UINT32((146u + 15u + 378u * i) * 48u / 5u, t->secs[i].pos);
    }
    t = disc(0, 6, 0);
    TEST_ASSERT_TRUE(t->fm);
    TEST_ASSERT_EQUAL_UINT16(250, t->rate_kbps);
    TEST_ASSERT_EQUAL_UINT8(26, t->count);
    for (unsigned i = 0; i < 26; i++) {
        TEST_ASSERT_EQUAL_UINT16(128, t->secs[i].size);
        TEST_ASSERT_EQUAL_UINT32((73u + 6u + 190u * i) * 96u / 5u, t->secs[i].pos);
    }
}

static void test_8_inch_format_with_5_inch_sector_counts_is_20(void) {
    /* The count must be the format's, 26 for both 8-inch ones [IDC3 0833] */
    type_a = IDC_DRIVE_8_INCH;
    shape[0] = SHAPE_8IN_DD;
    size_t n = cmd(0, 0x0C, 0x20, 5, 9);
    n = cmd(n, 0x0C, 0x00, 5, 16);
    run(n);
    const uint8_t want[] = {0x00, IDC_STATUS_BAD_PARAM, 0x00, IDC_STATUS_BAD_PARAM};
    TEST_ASSERT_EQUAL_size_t(sizeof want, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
}

static void test_8_inch_write_by_id_of_a_missing_sector_counts_two_blocks(void) {
    /* With no sector to go by, the block count is the format's: 256 bytes, two blocks [IDC3 0833] */
    type_a = IDC_DRIVE_8_INCH;
    shape[0] = SHAPE_8IN_DD;
    size_t n = cmd(0, 0x0F, 0x20, 5, 27); /* within the 52 the IDC allows, not on the disc */
    uint8_t rec[128];
    memset(rec, 0x66, sizeof rec);
    n = fake_bytes(script, n, rec, 128);
    n = fake_bytes(script, n, rec, 128);
    run(n);
    const uint8_t want[] = {0x00, 0x00, 0x02, 0x00, 0x00, IDC_STATUS_NOT_FOUND};
    TEST_ASSERT_EQUAL_size_t(sizeof want, f.nout);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
}

/* --- changing a disc between commands (idle_hook, idc_change_disc) ------------------------------ */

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

static void test_idle_hook_brackets_each_wait_for_a_command_byte_only(void) {
    size_t n = cmd(0, 0x02, 0x20, 1, 1);
    script[n++] = (fake_in_t)FB(0x00); /* the record's ack: a wait inside the command, not idle */
    n = cmd(n, 0x02, 0x20, 1, 2);
    script[n++] = (fake_in_t)FB(0x00);
    fake480z_init(&f, script, n);
    idc_init(&d, &f.io, NULL, 0);
    idc_set_drives(&d, &drives);
    n_idle = 0;
    d.idle_hook = record_idle;
    idc_run(&d);
    /* idle before each command byte, busy as soon as it has come; the last wait ends with the script */
    const bool want_idle[] = {true, false, true, false, true, false};
    const size_t want_pos[] = {0, 1, 5, 6, 10, 10};
    TEST_ASSERT_EQUAL_UINT(6, n_idle);
    for (unsigned i = 0; i < 6; i++) {
        TEST_ASSERT_EQUAL(want_idle[i], idle_calls[i].idle);
        TEST_ASSERT_EQUAL_UINT(want_pos[i], idle_calls[i].pos);
    }
}

/* Writes record 1 of drive A's track 9 (0xAB), leaving it in the cache. */
static void write_to_cache(void) {
    size_t n = cmd(0, 0x04, 0x20, 9, 1);
    uint8_t rec[128];
    memset(rec, 0xAB, sizeof rec);
    n = fake_bytes(script, n, rec, 128);
    run(n);
    TEST_ASSERT_EQUAL_HEX8(0x00, f.out[3]);
    TEST_ASSERT_EQUAL_UINT(0, saves);
}

/* Reads drive A's track 9 record 1 and returns its first byte. */
static uint8_t read_back(void) {
    size_t n = cmd(0, 0x02, 0x20, 9, 1);
    script[n++] = (fake_in_t)FB(0x00);
    fake480z_init(&f, script, n);
    idc_run(&d);
    TEST_ASSERT_EQUAL_HEX8(0x00, f.out[2]);
    return f.out[3];
}

static void test_changing_a_disc_writes_its_cached_track_to_the_old_disc_first(void) {
    write_to_cache();
    TEST_ASSERT_EQUAL_HEX8(IDC_STATUS_OK, idc_change_disc(&d, 0));
    TEST_ASSERT_EQUAL_UINT(1, saves);
    TEST_ASSERT_EQUAL_HEX8(0xAB, disc(0, 9, 0)->data[disc(0, 9, 0)->secs[0].data_off]);
}

static void test_after_a_disc_change_the_next_read_comes_from_the_new_disc(void) {
    write_to_cache();
    TEST_ASSERT_EQUAL_HEX8(IDC_STATUS_OK, idc_change_disc(&d, 0));
    nkept = 0; /* the new disc: the pattern, not what was written to the old one */
    TEST_ASSERT_EQUAL_HEX8(pattern(0, 9, 0, 1, 0), read_back());
}

static void test_a_disc_change_on_a_protected_disc_reports_40_and_still_forgets_the_track(void) {
    write_to_cache();
    read_only[0] = true;
    TEST_ASSERT_EQUAL_HEX8(IDC_STATUS_WRITE_PROTECT, idc_change_disc(&d, 0));
    TEST_ASSERT_EQUAL_UINT(0, saves);
    read_only[0] = false;
    TEST_ASSERT_EQUAL_HEX8(pattern(0, 9, 0, 1, 0), read_back());
}

static void test_a_disc_change_with_nothing_written_saves_nothing_and_leaves_the_other_drive(void) {
    size_t n = cmd(0, 0x04, 0x21, 9, 1); /* drive B's cache gets a change (B: is 21: docs/protocol.md) */
    uint8_t rec[128];
    memset(rec, 0xCD, sizeof rec);
    n = fake_bytes(script, n, rec, 128);
    n = cmd(n, 0x02, 0x20, 9, 1); /* and drive A's a clean track */
    script[n++] = (fake_in_t)FB(0x00);
    run(n);
    TEST_ASSERT_EQUAL_HEX8(IDC_STATUS_OK, idc_change_disc(&d, 0));
    TEST_ASSERT_EQUAL_UINT(0, saves); /* B's change is still only in its cache */
    TEST_ASSERT_EQUAL_HEX8(IDC_STATUS_OK, idc_change_disc(&d, 1));
    TEST_ASSERT_EQUAL_UINT(1, saves);
    TEST_ASSERT_EQUAL_HEX8(0xCD, disc(1, 9, 0)->data[disc(1, 9, 0)->secs[0].data_off]);
}

/* --- what the unit is doing (activity_hook) ------------------------------------------------------------- */

static idc_activity_t acts[16];
static unsigned n_acts;

static void record_activity(void *ctx, const idc_activity_t *a) {
    (void)ctx;
    TEST_ASSERT_TRUE(n_acts < sizeof acts / sizeof acts[0]);
    acts[n_acts++] = *a;
}

static void run_watched(size_t n) {
    fake480z_init(&f, script, n);
    idc_init(&d, &f.io, NULL, 0);
    idc_set_drives(&d, &drives);
    n_acts = 0;
    d.activity_hook = record_activity;
    idc_run(&d);
}

static void test_a_read_is_reported_started_with_its_drive_track_and_record_then_ended(void) {
    size_t n = cmd(0, 0x02, 0x23, 12, 5); /* 23: drive B side 1 (docs/protocol.md, "The drive byte") */
    script[n++] = (fake_in_t)FB(0x00);
    run_watched(n);
    TEST_ASSERT_EQUAL_UINT(3, n_acts);
    TEST_ASSERT_EQUAL(IDC_ACT_START, acts[0].stage);
    TEST_ASSERT_EQUAL_HEX8(0x02, acts[0].cmd);
    TEST_ASSERT_FALSE(acts[0].has_drive);
    TEST_ASSERT_EQUAL(IDC_ACT_DRIVE, acts[1].stage);
    TEST_ASSERT_TRUE(acts[1].has_drive);
    TEST_ASSERT_EQUAL_UINT8(1, acts[1].drive);
    TEST_ASSERT_EQUAL_UINT8(1, acts[1].side);
    TEST_ASSERT_TRUE(acts[1].has_track);
    TEST_ASSERT_EQUAL_UINT8(12, acts[1].track);
    TEST_ASSERT_EQUAL_UINT8(5, acts[1].third);
    TEST_ASSERT_EQUAL(IDC_ACT_END, acts[2].stage);
    TEST_ASSERT_EQUAL_HEX8(0x02, acts[2].cmd);
    TEST_ASSERT_EQUAL_UINT8(12, acts[2].track); /* the end keeps what the command was */
}

static void test_log_in_reports_its_drive_without_a_track(void) {
    script[0] = (fake_in_t)FB(0x01);
    script[1] = (fake_in_t)FB(0x00);
    run_watched(2);
    TEST_ASSERT_EQUAL_UINT(3, n_acts);
    TEST_ASSERT_TRUE(acts[1].has_drive);
    TEST_ASSERT_EQUAL_UINT8(0, acts[1].drive);
    TEST_ASSERT_FALSE(acts[1].has_track);
}

static void test_format_reports_its_track_and_sector_count(void) {
    size_t n = cmd(0, 0x0C, 0x21, 7, 16); /* drive B; the IDs are never sent: the script runs out */
    run_watched(n);
    TEST_ASSERT_TRUE(n_acts >= 3);
    TEST_ASSERT_EQUAL(IDC_ACT_DRIVE, acts[1].stage);
    TEST_ASSERT_EQUAL_UINT8(1, acts[1].drive);
    TEST_ASSERT_EQUAL_UINT8(7, acts[1].track);
    TEST_ASSERT_EQUAL_UINT8(16, acts[1].third);
    TEST_ASSERT_EQUAL(IDC_ACT_END, acts[n_acts - 1].stage);
}

static void test_commands_without_a_drive_and_unknown_ones_are_started_and_ended(void) {
    script[0] = (fake_in_t)FB(0x11);
    script[1] = (fake_in_t)FB(0x09);
    run_watched(2);
    TEST_ASSERT_EQUAL_UINT(4, n_acts);
    const idc_act_stage_t want[] = {IDC_ACT_START, IDC_ACT_END, IDC_ACT_START, IDC_ACT_END};
    for (unsigned i = 0; i < 4; i++) {
        TEST_ASSERT_EQUAL(want[i], acts[i].stage);
        TEST_ASSERT_FALSE(acts[i].has_drive);
    }
    TEST_ASSERT_EQUAL_HEX8(0x09, acts[3].cmd);
}

static void test_a_command_cut_short_by_a_reset_still_ends(void) {
    script[0] = (fake_in_t)FB(0x02);
    script[1] = (fake_in_t)FB(0x20);
    script[2] = (fake_in_t)FRESET;
    run_watched(3);
    TEST_ASSERT_EQUAL_UINT(2, n_acts);
    TEST_ASSERT_EQUAL(IDC_ACT_START, acts[0].stage);
    TEST_ASSERT_EQUAL(IDC_ACT_END, acts[1].stage);
}

/* The error log (09) of a drive byte, as the 480Z sends it. */
static size_t error_log(size_t n, uint8_t raw) {
    script[n++] = (fake_in_t)FB(0x09);
    script[n++] = (fake_in_t)FB(raw);
    return n;
}

/* Checks the k-th from last of the error logs a script ended with: accept, status, then the 7 bytes. */
static void expect_log(unsigned k_from_end, uint8_t total, uint8_t seek, uint8_t crc) {
    const size_t len = 9;
    TEST_ASSERT_TRUE(f.nout >= (k_from_end + 1) * len);
    const uint8_t want[] = {0x00, 0x00, total, 0x00, seek, crc, 0x00, 0x00, 0x00};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out + f.nout - (k_from_end + 1) * len, len);
}

static void test_a_missing_sector_read_by_id_then_by_record_is_two_seek_errors(void) {
    /* MAME trace doc (drive B without sector 4 of cylinder 2 side 0): <0E >00 <21 02 04 >00 >10, then
     * <09 >00 <01 >00 01 00 01 00 00 00 00; <02 >00 <21 02 19 >00 >10, then 09 gives 02 00 02 00 00 00 00 */
    disc(1, 2, 0)->secs[3].r = 0x55;
    size_t n = cmd(0, 0x0E, 0x21, 2, 4);
    n = error_log(n, 0x01);
    n = cmd(n, 0x02, 0x21, 2, 0x19);
    n = error_log(n, 0x01);
    run(n);
    TEST_ASSERT_EQUAL_size_t(3 + 9 + 3 + 9, f.nout);
    const uint8_t want[] = {0x00, 0x00, IDC_STATUS_NOT_FOUND, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
                            0x00, 0x00, IDC_STATUS_NOT_FOUND, 0x00, 0x00, 0x02, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out, sizeof want);
}

static void test_a_write_by_id_to_a_protected_disc_counts_in_the_total_only(void) {
    /* MAME trace doc (drive A write-protected): <0F >00 <20 02 04 >00 04, four blocks, >40; then
     * <09 >00 <00 >00 01 00 00 00 00 00 00 */
    read_only[0] = true;
    size_t n = cmd(0, 0x0F, 0x20, 2, 4);
    uint8_t rec[128];
    memset(rec, 0xFF, sizeof rec);
    for (int b = 0; b < 4; b++)
        n = fake_bytes(script, n, rec, 128);
    n = error_log(n, 0x00);
    run(n);
    TEST_ASSERT_EQUAL_HEX8(IDC_STATUS_WRITE_PROTECT, f.out[f.nout - 10]);
    expect_log(0, 1, 0, 0);
}

static void test_a_crc_error_counts_as_a_crc_error(void) {
    disc(0, 7, 1)->secs[4].flags = DISK_SEC_CRC_ERROR;
    size_t n = cmd(0, 0x02, 0x22, 7, 33); /* record 33: logical sector 8 = ID 5 */
    n = error_log(n, 0x02);               /* raw 02 is drive 0 side 1 */
    run(n);
    TEST_ASSERT_EQUAL_HEX8(IDC_STATUS_CRC, f.out[2]);
    expect_log(0, 1, 0, 1); /* status bit 3 [IDC3 081b] */
}

static void test_errors_count_against_the_side_they_were_on_and_good_reads_count_nothing(void) {
    size_t n = cmd(0, 0x0E, 0x22, 1, 12); /* drive 0 side 1: no sector 12 */
    n = cmd(n, 0x0E, 0x20, 1, 5);         /* drive 0 side 0: a good sector */
    for (int i = 0; i < 4; i++)
        script[n++] = (fake_in_t)FB(0x00);
    n = error_log(n, 0x02); /* C: */
    n = error_log(n, 0x00); /* A: */
    run(n);
    expect_log(1, 1, 1, 0);
    expect_log(0, 0, 0, 0);
}

static void test_a_command_refused_at_its_parameters_counts_nothing(void) {
    /* 20 and 80 at the status are no operation on the disc [IDC3 0f08: before any call to 0814] */
    present[1] = false;
    size_t n = cmd(0, 0x02, 0x20, 99, 1); /* past the last track: 20 */
    n = cmd(n, 0x02, 0x21, 5, 1);         /* drive B not ready: 80 */
    n = error_log(n, 0x00);
    n = error_log(n, 0x01); /* answered though B is empty */
    run(n);
    TEST_ASSERT_EQUAL_HEX8(IDC_STATUS_BAD_PARAM, f.out[1]);
    TEST_ASSERT_EQUAL_HEX8(IDC_STATUS_NOT_READY, f.out[3]);
    expect_log(1, 0, 0, 0);
    expect_log(0, 0, 0, 0);
}

static void test_logging_a_drive_in_clears_both_its_sides_and_no_other_drive(void) {
    /* [IDC3 0203-021a: the table of the drive's side 0 and the next; MAME trace doc: Z (06, 01) clears B's] */
    size_t n = cmd(0, 0x0E, 0x20, 1, 12);
    n = cmd(n, 0x0E, 0x22, 1, 12);
    n = cmd(n, 0x0E, 0x21, 1, 12);
    script[n++] = (fake_in_t)FB(0x01);
    script[n++] = (fake_in_t)FB(0x22); /* log in drive 0, by its side 1 */
    n = error_log(n, 0x00);
    n = error_log(n, 0x02);
    n = error_log(n, 0x01);
    run(n);
    expect_log(2, 0, 0, 0);
    expect_log(1, 0, 0, 0);
    expect_log(0, 1, 1, 0);
}

static void test_a_flush_counts_each_buffer_it_fails_to_write(void) {
    /* Writing back goes buffer by buffer, each through 07aa, and goes on after a failure [IDC3 1061-1086,
     * 1294 -> 076b -> 07aa -> 0814]: two part-written buffers on a protected disc are two failures. */
    read_only[0] = true;
    size_t n = write_records(0, 9, 1, 2, 0x5A); /* buffer 0 */
    n = write_records(n, 9, 5, 6, 0x5A);        /* buffer 1 */
    script[n++] = (fake_in_t)FB(0x08);
    script[n++] = (fake_in_t)FB(0x20);
    n = error_log(n, 0x00);
    run(n);
    TEST_ASSERT_EQUAL_HEX8(IDC_STATUS_WRITE_PROTECT | IDC_STATUS_WRITE_BACK, f.out[f.nout - 10]);
    expect_log(0, 2, 0, 0);
}

static void test_a_buffer_completed_on_a_protected_disc_is_one_failure(void) {
    read_only[0] = true;
    size_t n = write_records(0, 9, 1, 4, 0x5A);
    n = error_log(n, 0x00);
    run(n);
    TEST_ASSERT_EQUAL_HEX8(IDC_STATUS_WRITE_PROTECT, f.out[f.nout - 10]);
    expect_log(0, 1, 0, 0);
}

static void test_a_part_written_buffer_of_a_missing_sector_is_a_seek_error_on_flush(void) {
    /* Its write-back reads the sector first, and that read fails [IDC3 112a -> 127c -> 076f -> 07aa] */
    disc(0, 9, 0)->secs[0].r = 0x55;
    size_t n = write_records(0, 9, 1, 2, 0x5A);
    script[n++] = (fake_in_t)FB(0x08);
    script[n++] = (fake_in_t)FB(0x20);
    n = error_log(n, 0x00);
    run(n);
    TEST_ASSERT_EQUAL_HEX8(IDC_STATUS_NOT_FOUND | IDC_STATUS_WRITE_BACK, f.out[f.nout - 10]);
    expect_log(0, 1, 1, 0);
}

static void test_a_probe_that_finds_no_id_is_a_seek_error(void) {
    /* [IDC3 0bf9: 0814 with the status, before the type bits go in] */
    disk_track_t *t = disc(0, 4, 0);
    disk_track_clear(t, 4, 0);
    size_t n = 0;
    script[n++] = (fake_in_t)FB(0x06);
    script[n++] = (fake_in_t)FB(0x00);
    n = error_log(n, 0x00);
    run(n);
    TEST_ASSERT_EQUAL_HEX8(IDC_STATUS_NOT_FOUND, f.out[2]);
    expect_log(0, 1, 1, 0);
}

static void test_a_verify_stops_at_its_first_failure_and_counts_one(void) {
    /* [IDC3 04e8-0507: the first failure ends it; 0d2f: one call to 0814] */
    size_t n = 0;
    script[n++] = (fake_in_t)FB(0x0D);
    script[n++] = (fake_in_t)FB(0x20);
    script[n++] = (fake_in_t)FB(9);
    script[n++] = (fake_in_t)FB(9);
    const uint8_t ids[9] = {0x55, 0x56, 1, 2, 3, 4, 5, 6, 7};
    for (unsigned i = 0; i < 9; i++)
        script[n++] = (fake_in_t)FB(ids[i]);
    n = error_log(n, 0x00);
    run(n);
    TEST_ASSERT_EQUAL_HEX8(IDC_STATUS_NOT_FOUND, f.out[2]);
    expect_log(0, 1, 1, 0);
}

static void test_the_counts_wrap_as_the_idc_s_do(void) {
    /* 256 failures: the seek count is 8 bits and wraps to 0 [IDC3 0818: INC (IY+0A)]; the total carries into
     * its high byte [0829-082e] */
    size_t n = 0;
    for (int i = 0; i < 256; i++)
        n = cmd(n, 0x0E, 0x20, 1, 12);
    n = error_log(n, 0x00);
    run(n);
    const uint8_t want[] = {0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, f.out + f.nout - 9, 9);
}

static void test_command_names_and_which_write(void) {
    /* docs/protocol.md, "Command table" */
    TEST_ASSERT_EQUAL_STRING("read", idc_command_name(0x02));
    TEST_ASSERT_EQUAL_STRING("boot block", idc_command_name(0xFF));
    TEST_ASSERT_EQUAL_STRING("format", idc_command_name(0x0C));
    TEST_ASSERT_EQUAL_STRING("error log", idc_command_name(0x09)); /* IDC3 0ca3; DOC's "Error log" */
    TEST_ASSERT_EQUAL_STRING("?", idc_command_name(0x80));
    const uint8_t writes[] = {0x03, 0x04, 0x08, 0x0C, 0x0F, 0x10};
    for (unsigned c = 0; c < 256; c++) {
        bool w = memchr(writes, (int)c, sizeof writes) != NULL;
        TEST_ASSERT_EQUAL_MESSAGE(w, idc_command_writes((uint8_t)c), "writes");
    }
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_login_ready_and_not_ready);
    RUN_TEST(test_idle_hook_brackets_each_wait_for_a_command_byte_only);
    RUN_TEST(test_a_read_is_reported_started_with_its_drive_track_and_record_then_ended);
    RUN_TEST(test_log_in_reports_its_drive_without_a_track);
    RUN_TEST(test_format_reports_its_track_and_sector_count);
    RUN_TEST(test_commands_without_a_drive_and_unknown_ones_are_started_and_ended);
    RUN_TEST(test_a_command_cut_short_by_a_reset_still_ends);
    RUN_TEST(test_command_names_and_which_write);
    RUN_TEST(test_changing_a_disc_writes_its_cached_track_to_the_old_disc_first);
    RUN_TEST(test_after_a_disc_change_the_next_read_comes_from_the_new_disc);
    RUN_TEST(test_a_disc_change_on_a_protected_disc_reports_40_and_still_forgets_the_track);
    RUN_TEST(test_a_disc_change_with_nothing_written_saves_nothing_and_leaves_the_other_drive);
    RUN_TEST(test_read_mfm_record_maps_to_sector_and_offset);
    RUN_TEST(test_read_side_1_and_fm_track_0);
    RUN_TEST(test_mfm_records_follow_the_2_to_1_skew);
    RUN_TEST(test_record_limit_is_the_formats_not_the_tracks);
    RUN_TEST(test_cpm_drives_c_and_d_are_the_second_sides_of_drives_a_and_b);
    RUN_TEST(test_wrong_density_is_record_not_found);
    RUN_TEST(test_bad_track_record_and_drive);
    RUN_TEST(test_an_80_track_drive_takes_tracks_past_a_40_track_disc);
    RUN_TEST(test_write_goes_to_the_cache_and_reaches_the_disc_on_flush);
    RUN_TEST(test_moving_to_another_track_writes_the_changed_one_back);
    RUN_TEST(test_a_write_takes_its_record_before_any_card_work);
    RUN_TEST(test_write_protected_disc_reports_41_on_flush);
    RUN_TEST(test_a_failed_write_back_loses_the_change);
    RUN_TEST(test_a_write_back_error_on_a_track_change_is_the_reads_result);
    RUN_TEST(test_a_write_completing_a_sector_writes_it_at_once);
    RUN_TEST(test_a_write_completing_a_sector_on_a_protected_disc_is_40);
    RUN_TEST(test_a_write_to_a_missing_sector_fails_when_the_sector_is_complete);
    RUN_TEST(test_a_partial_write_to_a_missing_sector_fails_on_flush_with_bit_0);
    RUN_TEST(test_a_record_past_the_end_of_a_short_sector_reads_as_not_found);
    RUN_TEST(test_a_write_past_the_end_of_a_short_sector_fails_and_leaves_the_track_whole);
    RUN_TEST(test_drive_map_from_05_swaps_drives);
    RUN_TEST(test_duplicate_ids_are_chosen_by_rotation);
    RUN_TEST(test_crc_error_sector_reads_as_08);
    RUN_TEST(test_read_by_id_sends_the_block_count_then_each_block);
    RUN_TEST(test_read_by_id_of_a_missing_sector_is_10);
    RUN_TEST(test_write_by_id_writes_at_once);
    RUN_TEST(test_write_by_id_to_a_protected_disc_is_40);
    RUN_TEST(test_format_lays_down_a_fresh_track_in_the_given_order);
    RUN_TEST(test_format_spaces_mfm_sectors_as_the_idc_writes_them);
    RUN_TEST(test_format_spaces_fm_sectors_as_the_idc_writes_them);
    RUN_TEST(test_format_with_the_wrong_sector_count_is_20_and_takes_no_ids);
    RUN_TEST(test_verify_finds_odd_ids_and_reports_a_missing_one);
    RUN_TEST(test_probe_reports_density_and_drive_type);
    RUN_TEST(test_probe_of_a_40_track_disc_in_an_80_track_drive_is_0a);
    RUN_TEST(test_an_8_inch_drive_takes_77_tracks);
    RUN_TEST(test_8_inch_records_per_track_are_26_fm_and_52_mfm);
    RUN_TEST(test_8_inch_mfm_records_follow_the_pair_skew);
    RUN_TEST(test_8_inch_fm_records_are_their_sector_ids);
    RUN_TEST(test_8_inch_fm_buffers_fill_in_the_idc_s_order);
    RUN_TEST(test_the_last_8_inch_fm_buffer_is_never_complete);
    RUN_TEST(test_an_8_inch_mfm_buffer_is_two_sectors);
    RUN_TEST(test_probe_of_an_8_inch_drive_gives_its_size_and_density_only);
    RUN_TEST(test_a_drive_following_its_image_is_8_inch_only_when_the_image_says);
    RUN_TEST(test_8_inch_format_lays_26_sectors_as_the_idc_writes_them);
    RUN_TEST(test_8_inch_format_with_5_inch_sector_counts_is_20);
    RUN_TEST(test_8_inch_write_by_id_of_a_missing_sector_counts_two_blocks);
    RUN_TEST(test_a_missing_sector_read_by_id_then_by_record_is_two_seek_errors);
    RUN_TEST(test_a_write_by_id_to_a_protected_disc_counts_in_the_total_only);
    RUN_TEST(test_a_crc_error_counts_as_a_crc_error);
    RUN_TEST(test_errors_count_against_the_side_they_were_on_and_good_reads_count_nothing);
    RUN_TEST(test_a_command_refused_at_its_parameters_counts_nothing);
    RUN_TEST(test_logging_a_drive_in_clears_both_its_sides_and_no_other_drive);
    RUN_TEST(test_a_flush_counts_each_buffer_it_fails_to_write);
    RUN_TEST(test_a_buffer_completed_on_a_protected_disc_is_one_failure);
    RUN_TEST(test_a_part_written_buffer_of_a_missing_sector_is_a_seek_error_on_flush);
    RUN_TEST(test_a_probe_that_finds_no_id_is_a_seek_error);
    RUN_TEST(test_a_verify_stops_at_its_first_failure_and_counts_one);
    RUN_TEST(test_the_counts_wrap_as_the_idc_s_do);
    return UNITY_END();
}
