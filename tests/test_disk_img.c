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
#include "core/disk_img.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/disk_imd.h"
#include "support/synth_disc.h"
#include "support/testdata.h"
#include "unity.h"

/*
 * Expected offsets are worked out by hand from RM's formats (disk_img.h): cylinder 0 is 16 x 128 = 2048 bytes a
 * side, the others 9 x 512 = 4608 (or 2048 on a single-density disc), side 1 after all of side 0. The real-data
 * tests check the same layout against images made elsewhere (FlashFloppy's .img files, RM FORMAT's IMDs in MAME).
 */
#define QD2S 732160u
#define QD1S 366080u
#define DD2S 363520u
#define DD1S 181760u
#define SD2S 163840u
#define SD1S 81920u

/* A file whose every byte is a function of its offset, so a 732160-byte image needs no memory (the tests also run
 * on the Pico 2). Writes are logged, not stored. */
static uint32_t file_len;
static bool fail_writes;
typedef struct {
    uint32_t off, len;
    uint8_t first;
} write_t;
static write_t writes[32];
static unsigned nwrites;
static disk_track_t t;

static uint8_t pattern(uint32_t off) {
    return (uint8_t)((off * 2654435761u) >> 24);
}

static bool v_read(void *ctx, uint32_t off, void *buf, uint32_t len) {
    (void)ctx;
    if (off > file_len || len > file_len - off) return false;
    for (uint32_t i = 0; i < len; i++)
        ((uint8_t *)buf)[i] = pattern(off + i);
    return true;
}

static bool v_write(void *ctx, uint32_t off, const void *buf, uint32_t len) {
    (void)ctx;
    if (fail_writes || off > file_len || len > file_len - off) return false;
    TEST_ASSERT_TRUE(nwrites < sizeof writes / sizeof writes[0]);
    writes[nwrites++] = (write_t){off, len, ((const uint8_t *)buf)[0]};
    return true;
}

static void open_img(disk_img_t *img, uint32_t len) {
    file_len = len;
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_open(img, v_read, NULL, len));
}

/* The track loaded at cyl/side: count sectors of size bytes, IDs 1.., C = cyl, H = 0, data from the file at off. */
static void track_is(bool fm, unsigned count, uint16_t size, unsigned cyl, uint32_t off) {
    TEST_ASSERT_EQUAL(fm, t.fm);
    TEST_ASSERT_EQUAL_UINT16(fm ? 125 : 250, t.rate_kbps);
    TEST_ASSERT_EQUAL_UINT8(count, t.count);
    for (unsigned i = 0; i < count; i++) {
        const disk_sector_t *s = &t.secs[i];
        TEST_ASSERT_EQUAL_UINT8(cyl, s->c);
        TEST_ASSERT_EQUAL_UINT8(0, s->h);
        TEST_ASSERT_EQUAL_UINT8(i + 1, s->r);
        TEST_ASSERT_EQUAL_UINT8(fm ? 0 : 2, s->n);
        TEST_ASSERT_EQUAL_UINT16(size, s->size);
        TEST_ASSERT_EQUAL_HEX8(0, s->flags);
        for (unsigned b = 0; b < size; b++)
            TEST_ASSERT_EQUAL_HEX8(pattern(off + i * size + b), t.data[s->data_off + b]);
    }
}

void setUp(void) {
    file_len = 0;
    fail_writes = false;
    nwrites = 0;
}
void tearDown(void) {}

/* --- opening ----------------------------------------------------------------------------------------- */

static void test_each_of_rms_six_sizes_opens_with_its_cylinders_and_sides(void) {
    static const struct {
        uint32_t len;
        unsigned cyls, sides;
        bool mfm;
    } want[] = {{SD1S, 40, 1, false}, {SD2S, 40, 2, false}, {DD1S, 40, 1, true},
                {DD2S, 40, 2, true},  {QD1S, 80, 1, true},  {QD2S, 80, 2, true}};
    for (unsigned i = 0; i < sizeof want / sizeof want[0]; i++) {
        disk_img_t img;
        open_img(&img, want[i].len);
        TEST_ASSERT_EQUAL_UINT(want[i].cyls, img.cylinders);
        TEST_ASSERT_EQUAL_UINT(want[i].sides, img.sides);
        TEST_ASSERT_EQUAL(want[i].mfm, img.mfm);
    }
}

static void test_any_other_size_is_a_format_error(void) {
    static const uint32_t bad[] = {0, 1, 2048, QD2S - 1, QD2S + 1, 737280 /* PC 720 KB */, 368640, SD1S + 128};
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        disk_img_t img;
        TEST_ASSERT_EQUAL(DISK_ERR_FORMAT, disk_img_open(&img, v_read, NULL, bad[i]));
    }
}

/* --- loading ----------------------------------------------------------------------------------------- */

static void test_cylinder_0_is_sixteen_128_byte_fm_sectors(void) {
    disk_img_t img;
    open_img(&img, QD2S);
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_load(&img, 0, 0, &t));
    track_is(true, 16, 128, 0, 0);
}

static void test_the_other_cylinders_are_nine_512_byte_mfm_sectors(void) {
    disk_img_t img;
    open_img(&img, QD2S);
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_load(&img, 1, 0, &t));
    track_is(false, 9, 512, 1, 2048);
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_load(&img, 79, 0, &t));
    track_is(false, 9, 512, 79, 2048 + 78 * 4608);
}

static void test_side_1_follows_the_whole_of_side_0_and_records_head_0(void) {
    disk_img_t img;
    open_img(&img, QD2S);
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_load(&img, 0, 1, &t));
    TEST_ASSERT_EQUAL_UINT8(1, t.side);
    track_is(true, 16, 128, 0, 366080);
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_load(&img, 5, 1, &t));
    track_is(false, 9, 512, 5, 366080 + 2048 + 4 * 4608);
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_load(&img, 79, 1, &t));
    track_is(false, 9, 512, 79, 366080 + 2048 + 78 * 4608); /* the file's last 4608 bytes */
}

static void test_a_double_density_disc_has_40_cylinders_a_side(void) {
    disk_img_t img;
    open_img(&img, DD2S);
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_load(&img, 39, 0, &t));
    track_is(false, 9, 512, 39, 2048 + 38 * 4608);
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_load(&img, 0, 1, &t));
    track_is(true, 16, 128, 0, 181760);
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_load(&img, 39, 1, &t));
    track_is(false, 9, 512, 39, 181760 + 2048 + 38 * 4608);
}

static void test_a_single_density_disc_is_fm_throughout(void) {
    disk_img_t img;
    open_img(&img, SD2S);
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_load(&img, 20, 0, &t));
    track_is(true, 16, 128, 20, 20 * 2048);
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_load(&img, 39, 1, &t));
    track_is(true, 16, 128, 39, 81920 + 39 * 2048);
}

/* Where RM's FORMAT lays them [IDC3 036d, 0409]: FM 79 bytes in then 188 apart at 32 cells a byte; MFM 161 bytes
 * in then 654 apart at 16 cells a byte. */
static void test_sectors_lie_where_rms_format_puts_them(void) {
    disk_img_t img;
    open_img(&img, QD2S);
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_load(&img, 0, 0, &t));
    TEST_ASSERT_EQUAL_UINT32(2528, t.secs[0].pos);
    TEST_ASSERT_EQUAL_UINT32(2528 + 6016, t.secs[1].pos);
    TEST_ASSERT_EQUAL_UINT32(2528 + 15 * 6016, t.secs[15].pos);
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_load(&img, 1, 0, &t));
    TEST_ASSERT_EQUAL_UINT32(2576, t.secs[0].pos);
    TEST_ASSERT_EQUAL_UINT32(2576 + 10464, t.secs[1].pos);
    TEST_ASSERT_EQUAL_UINT32(2576 + 8 * 10464, t.secs[8].pos);
}

static void test_tracks_the_image_lacks_are_unformatted(void) {
    disk_img_t img;
    open_img(&img, QD1S);
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_load(&img, 3, 1, &t));
    TEST_ASSERT_EQUAL_UINT8(0, t.count);
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_load(&img, 80, 0, &t));
    TEST_ASSERT_EQUAL_UINT8(0, t.count);
    open_img(&img, DD2S);
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_load(&img, 40, 1, &t));
    TEST_ASSERT_EQUAL_UINT8(0, t.count);
    TEST_ASSERT_EQUAL(DISK_ERR_RANGE, disk_img_load(&img, 0, 2, &t));
}

/* --- saving ------------------------------------------------------------------------------------------ */

static void test_a_track_in_id_order_is_saved_in_place_in_one_write(void) {
    disk_img_t img;
    open_img(&img, QD2S);
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_load(&img, 3, 1, &t));
    static uint8_t sec[512];
    memset(sec, 0xA5, sizeof sec);
    disk_track_write(&t, 0, sec);
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_save(&img, v_write, NULL, &t));
    TEST_ASSERT_EQUAL_UINT(1, nwrites);
    TEST_ASSERT_EQUAL_UINT32(366080 + 2048 + 2 * 4608, writes[0].off);
    TEST_ASSERT_EQUAL_UINT32(4608, writes[0].len);
    TEST_ASSERT_EQUAL_HEX8(0xA5, writes[0].first);
}

/* A track as FORMAT makes it (core/idc_disk.c), with the IDs in the order given. */
static void formatted(unsigned cyl, unsigned side, bool fm, const uint8_t *ids, unsigned n) {
    disk_track_clear(&t, (uint8_t)cyl, (uint8_t)side);
    t.fm = fm;
    t.rate_kbps = fm ? 125 : 250;
    for (unsigned i = 0; i < n; i++) {
        disk_sector_t s = {.c = (uint8_t)cyl,
                           .h = 0,
                           .r = ids[i],
                           .n = fm ? 0 : 2,
                           .size = fm ? 128 : 512,
                           .pos = disk_rm_format_pos(fm, i)};
        TEST_ASSERT_EQUAL(DISK_OK, disk_track_add(&t, &s, NULL));
        memset(t.data + t.secs[i].data_off, ids[i], s.size);
    }
}

static void test_a_track_laid_down_in_another_order_is_stored_by_id(void) {
    disk_img_t img;
    open_img(&img, DD1S);
    const uint8_t ids[9] = {1, 6, 2, 7, 3, 8, 4, 9, 5};
    formatted(2, 0, false, ids, 9);
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_save(&img, v_write, NULL, &t));
    TEST_ASSERT_EQUAL_UINT(9, nwrites);
    for (unsigned i = 0; i < 9; i++) {
        TEST_ASSERT_EQUAL_UINT32(2048 + 4608 + (ids[i] - 1u) * 512u, writes[i].off);
        TEST_ASSERT_EQUAL_UINT32(512, writes[i].len);
        TEST_ASSERT_EQUAL_HEX8(ids[i], writes[i].first);
    }
}

static void test_a_formatted_fm_track_0_is_saved(void) {
    disk_img_t img;
    open_img(&img, QD2S);
    const uint8_t ids[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    formatted(0, 1, true, ids, 16);
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_save(&img, v_write, NULL, &t));
    TEST_ASSERT_EQUAL_UINT(1, nwrites);
    TEST_ASSERT_EQUAL_UINT32(366080, writes[0].off);
    TEST_ASSERT_EQUAL_UINT32(2048, writes[0].len);
}

static void save_refused(disk_img_t *img) {
    TEST_ASSERT_EQUAL(DISK_ERR_LAYOUT, disk_img_save(img, v_write, NULL, &t));
    TEST_ASSERT_EQUAL_UINT(0, nwrites);
}

static void test_a_track_the_file_cannot_hold_is_refused_and_nothing_written(void) {
    disk_img_t img;
    open_img(&img, QD2S);
    const uint8_t mfm[9] = {1, 2, 3, 4, 5, 6, 7, 8, 9};
    const uint8_t fm[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};

    formatted(0, 0, false, mfm, 9); /* MFM on cylinder 0 */
    save_refused(&img);
    formatted(4, 0, true, fm, 16); /* FM on an MFM cylinder */
    save_refused(&img);
    formatted(4, 0, false, mfm, 8); /* a sector short */
    save_refused(&img);
    const uint8_t dup[9] = {1, 2, 3, 4, 5, 6, 7, 8, 8};
    formatted(4, 0, false, dup, 9);
    save_refused(&img);
    const uint8_t zero[9] = {0, 1, 2, 3, 4, 5, 6, 7, 8};
    formatted(4, 0, false, zero, 9);
    save_refused(&img);
    const uint8_t ten[9] = {2, 3, 4, 5, 6, 7, 8, 9, 10};
    formatted(4, 0, false, ten, 9);
    save_refused(&img);

    formatted(4, 0, false, mfm, 9);
    t.secs[3].flags = DISK_SEC_CRC_ERROR;
    save_refused(&img);
    formatted(4, 0, false, mfm, 9);
    t.secs[3].flags = DISK_SEC_DELETED;
    save_refused(&img);
    formatted(4, 0, false, mfm, 9);
    t.secs[3].h = 1;
    save_refused(&img);
    formatted(4, 0, false, mfm, 9);
    t.secs[3].c = 5;
    save_refused(&img);
    formatted(4, 0, false, mfm, 9);
    t.secs[3].size = 256;
    save_refused(&img);
    disk_track_clear(&t, 4, 0); /* unformatted */
    save_refused(&img);
}

static void test_saving_a_track_the_image_lacks_is_a_range_error(void) {
    disk_img_t img;
    open_img(&img, QD1S);
    const uint8_t ids[9] = {1, 2, 3, 4, 5, 6, 7, 8, 9};
    formatted(4, 1, false, ids, 9);
    TEST_ASSERT_EQUAL(DISK_ERR_RANGE, disk_img_save(&img, v_write, NULL, &t));
    formatted(80, 0, false, ids, 9);
    TEST_ASSERT_EQUAL(DISK_ERR_RANGE, disk_img_save(&img, v_write, NULL, &t));
    TEST_ASSERT_EQUAL_UINT(0, nwrites);
}

static void test_a_failed_write_is_an_io_error(void) {
    disk_img_t img;
    open_img(&img, QD2S);
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_load(&img, 7, 0, &t));
    fail_writes = true;
    TEST_ASSERT_EQUAL(DISK_ERR_IO, disk_img_save(&img, v_write, NULL, &t));
}

/* --- real discs (testdata/, never committed; missing data fails) -------------------------------- */

typedef struct {
    uint8_t *p;
    uint32_t n;
} blob_t;

static blob_t slurp(const char *name) {
    RMFE_NEEDS_TESTDATA();
    const char *dir = getenv("RMFE_TESTDATA");
    TEST_ASSERT_NOT_NULL_MESSAGE(dir, "RMFE_TESTDATA not set");
    char path[1024];
    snprintf(path, sizeof path, "%s/images/%s", dir, name);
    FILE *fp = fopen(path, "rb");
    TEST_ASSERT_NOT_NULL_MESSAGE(fp, path);
    fseek(fp, 0, SEEK_END);
    long n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    blob_t b = {malloc((size_t)n), (uint32_t)n};
    TEST_ASSERT_NOT_NULL(b.p);
    TEST_ASSERT_EQUAL_size_t((size_t)n, fread(b.p, 1, (size_t)n, fp));
    fclose(fp);
    return b;
}

static bool blob_read(void *ctx, uint32_t off, void *buf, uint32_t len) {
    const blob_t *b = ctx;
    if (off > b->n || len > b->n - off) return false;
    memcpy(buf, b->p + off, len);
    return true;
}

static bool blob_write(void *ctx, uint32_t off, const void *buf, uint32_t len) {
    blob_t *b = ctx;
    if (off > b->n || len > b->n - off) return false;
    memcpy(b->p + off, buf, len);
    return true;
}

static disk_track_t t2;

/*
 * Every track of an IMD that RM's FORMAT made (in MAME, files added with cpmdw: docs/acceptance.md) saved into an
 * IMG of that format's size, then loaded back: the same sectors, IDs and data, and every byte of the file written.
 * So the six sizes and the shapes of their tracks are RM's.
 */
static void imd_file_saves_into_img(blob_t imd_file, uint32_t img_len) {
    disk_imd_t imd;
    TEST_ASSERT_EQUAL(DISK_OK, disk_imd_open(&imd, blob_read, &imd_file, imd_file.n));
    blob_t img_file = {malloc(img_len), img_len};
    TEST_ASSERT_NOT_NULL(img_file.p);
    memset(img_file.p, 0, img_len);
    disk_img_t img;
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_open(&img, blob_read, &img_file, img_len));
    TEST_ASSERT_EQUAL_UINT(imd.cylinders, img.cylinders);
    TEST_ASSERT_EQUAL_UINT(imd.sides, img.sides);
    uint32_t bytes = 0;
    for (unsigned c = 0; c < imd.cylinders; c++) {
        for (unsigned s = 0; s < imd.sides; s++) {
            TEST_ASSERT_EQUAL(DISK_OK, disk_imd_load(&imd, c, s, &t));
            TEST_ASSERT_EQUAL(DISK_OK, disk_img_save(&img, blob_write, &img_file, &t));
            for (unsigned i = 0; i < t.count; i++)
                bytes += t.secs[i].size;
        }
    }
    TEST_ASSERT_EQUAL_UINT32(img_len, bytes);
    for (unsigned c = 0; c < imd.cylinders; c++) {
        for (unsigned s = 0; s < imd.sides; s++) {
            TEST_ASSERT_EQUAL(DISK_OK, disk_imd_load(&imd, c, s, &t));
            TEST_ASSERT_EQUAL(DISK_OK, disk_img_load(&img, c, s, &t2));
            TEST_ASSERT_EQUAL(t.fm, t2.fm);
            TEST_ASSERT_EQUAL_UINT16(t.rate_kbps, t2.rate_kbps);
            TEST_ASSERT_EQUAL_UINT8(t.count, t2.count);
            for (unsigned i = 0; i < t.count; i++) {
                TEST_ASSERT_EQUAL_UINT8(t.secs[i].c, t2.secs[i].c);
                TEST_ASSERT_EQUAL_UINT8(t.secs[i].h, t2.secs[i].h);
                TEST_ASSERT_EQUAL_UINT8(t.secs[i].r, t2.secs[i].r);
                TEST_ASSERT_EQUAL_UINT8(t.secs[i].n, t2.secs[i].n);
                TEST_ASSERT_EQUAL_UINT16(t.secs[i].size, t2.secs[i].size);
                TEST_ASSERT_EQUAL_HEX8_ARRAY(t.data + t.secs[i].data_off, t2.data + t2.secs[i].data_off,
                                             t.secs[i].size);
            }
        }
    }
    free(img_file.p);
}

static void imd_saves_into_img(const char *name, uint32_t img_len) {
    blob_t imd_file = slurp(name);
    imd_file_saves_into_img(imd_file, img_len);
    free(imd_file.p);
}

/* The same for synthetic IMDs in RM FORMAT's six shapes (support/synth_disc.h), which run anywhere. */
static void test_synthetic_rm_format_imds_fill_img_files_of_their_sizes(void) {
    RMFE_PC_ONLY();
    const struct {
        synth_disc_t d;
        uint32_t len;
    } shapes[] = {{{40, 1, true, false, 1}, SD1S},  {{40, 2, true, false, 2}, SD2S},  {{40, 1, false, false, 3}, DD1S},
                  {{40, 2, false, false, 4}, DD2S}, {{80, 1, false, false, 5}, QD1S}, {{80, 2, false, false, 6}, QD2S}};
    uint32_t cap = 800u * 1024u;
    blob_t imd_file = {malloc(cap), 0};
    TEST_ASSERT_NOT_NULL(imd_file.p);
    for (unsigned k = 0; k < sizeof shapes / sizeof shapes[0]; k++) {
        imd_file.n = synth_imd(&shapes[k].d, imd_file.p, cap);
        TEST_ASSERT_NOT_EQUAL_UINT32(0, imd_file.n);
        imd_file_saves_into_img(imd_file, shapes[k].len);
    }
    free(imd_file.p);
}

static void test_real_rm_format_imds_fill_img_files_of_their_sizes(void) {
    imd_saves_into_img("RMFE-SD-1S.IMD", SD1S);
    imd_saves_into_img("RMFE-SD-2S.IMD", SD2S);
    imd_saves_into_img("RMFE-DD-1S.IMD", DD1S);
    imd_saves_into_img("RMFE-DD-2S.IMD", DD2S);
    imd_saves_into_img("RMFE-QD-1S.IMD", QD1S);
    imd_saves_into_img("RMFE-QD-2S.IMD", QD2S);
}

/*
 * FlashFloppy images from a real disc (the .img files in testdata/images, quad density, two-sided). Cylinder 2 of side
 * 0 is CP/M itself, the same as on RM's system disc; cylinder 3's first sector starts the directory on each side, whose
 * first entries cpmdw lists: PIP.COM on side 0 (A:) and DEMO.ZSM on side 1 (C:).
 */
static void test_real_flashfloppy_img_has_cpm_and_a_directory_on_each_side(void) {
    blob_t sys = slurp("480Z_RML_system-cpm2.2f-basic5.3g-basic6.3b.imd");
    blob_t raw = slurp("basiczasm.img");
    disk_imd_t imd;
    disk_img_t img;
    TEST_ASSERT_EQUAL(DISK_OK, disk_imd_open(&imd, blob_read, &sys, sys.n));
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_open(&img, blob_read, &raw, raw.n));
    TEST_ASSERT_EQUAL_UINT(80, img.cylinders);
    TEST_ASSERT_EQUAL_UINT(2, img.sides);

    TEST_ASSERT_EQUAL(DISK_OK, disk_imd_load(&imd, 2, 0, &t));
    TEST_ASSERT_EQUAL(DISK_OK, disk_img_load(&img, 2, 0, &t2));
    TEST_ASSERT_EQUAL_UINT8(9, t.count);
    for (unsigned r = 1; r <= 9; r++) {
        int a = disk_track_find(&t, (uint8_t)r, 0), b = disk_track_find(&t2, (uint8_t)r, 0);
        TEST_ASSERT_TRUE(a >= 0 && b >= 0);
        TEST_ASSERT_EQUAL_HEX8_ARRAY(t.data + t.secs[a].data_off, t2.data + t2.secs[b].data_off, 512);
    }

    static const char *first[2] = {"\0PIP     COM", "\0DEMO    ZSM"};
    for (unsigned side = 0; side < 2; side++) {
        TEST_ASSERT_EQUAL(DISK_OK, disk_img_load(&img, 3, side, &t2));
        TEST_ASSERT_EQUAL_HEX8_ARRAY(first[side], t2.data + t2.secs[0].data_off, 12);
    }
    free(sys.p);
    free(raw.p);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_each_of_rms_six_sizes_opens_with_its_cylinders_and_sides);
    RUN_TEST(test_any_other_size_is_a_format_error);
    RUN_TEST(test_cylinder_0_is_sixteen_128_byte_fm_sectors);
    RUN_TEST(test_the_other_cylinders_are_nine_512_byte_mfm_sectors);
    RUN_TEST(test_side_1_follows_the_whole_of_side_0_and_records_head_0);
    RUN_TEST(test_a_double_density_disc_has_40_cylinders_a_side);
    RUN_TEST(test_a_single_density_disc_is_fm_throughout);
    RUN_TEST(test_sectors_lie_where_rms_format_puts_them);
    RUN_TEST(test_tracks_the_image_lacks_are_unformatted);
    RUN_TEST(test_a_track_in_id_order_is_saved_in_place_in_one_write);
    RUN_TEST(test_a_track_laid_down_in_another_order_is_stored_by_id);
    RUN_TEST(test_a_formatted_fm_track_0_is_saved);
    RUN_TEST(test_a_track_the_file_cannot_hold_is_refused_and_nothing_written);
    RUN_TEST(test_saving_a_track_the_image_lacks_is_a_range_error);
    RUN_TEST(test_a_failed_write_is_an_io_error);
    RUN_TEST(test_real_rm_format_imds_fill_img_files_of_their_sizes);
    RUN_TEST(test_synthetic_rm_format_imds_fill_img_files_of_their_sizes);
    RUN_TEST(test_real_flashfloppy_img_has_cpm_and_a_directory_on_each_side);
    return UNITY_END();
}
