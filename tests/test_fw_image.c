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
#include "core/fw_image.h"

#include <string.h>

#include "unity.h"

/*
 * Synthetic images and UF2 files, built here from the published layouts, not from the code under test: UF2 from
 * github.com/microsoft/uf2 (magic numbers, the 32-byte header, family flag 0x2000), the metadata block from the
 * RP2350 datasheet 5.9 (start marker ffffded3, items with a type byte and a size in words, IMAGE_TYPE 0x42 with the
 * flags in its top half, VERSION 0x48 of two words with the minor then the major, LAST 0xff with a two-byte size,
 * a link word and end marker ab123579), and the SDK's binary info (header 7188ebf2, start, end, copy table,
 * e71aa390; ID_AND_STRING entries of type 6, tag "RP", id, string address). The positions match 1.4.1's image: the
 * binary info header at 0x124, the IMAGE_DEF at 0x138. Release-shaped files start with an absolute-family block at
 * 0x10ffff00, as picotool's are.
 */

#define BASE                0x10000000u
#define IMG_MAX             (16u * 1024u)
#define ARM_S               0xe48bff59u
#define ABSOLUTE            0xe48bff57u
#define RISCV               0xe48bff5au
#define TYPE_EXE_ARM_RP2350 0x1021u /* EXE, security S (2 << 4), Arm, RP2350 (1 << 12) */
#define TBYB                0x8000u

static uint8_t img[IMG_MAX];
static uint32_t img_len;
static uint8_t uf2[(IMG_MAX / 256u + 2u) * 512u];
static uint32_t uf2_len;
static uint8_t scratch[FW_IMAGE_SCAN_BYTES];

void setUp(void) {}
void tearDown(void) {}

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

typedef struct {
    const char *name;    /* NULL: no name entry */
    const char *version; /* NULL: no version entry */
    bool binary_info;
    uint16_t type_flags;
    bool has_version_item;
    uint16_t major, minor;
} spec_t;

static spec_t ours(void) {
    return (spec_t){"RMFloppyEmulator", "1.5.2", true, TYPE_EXE_ARM_RP2350 | TBYB, true, 1, 5002};
}

/* An image of len bytes as the spec says. */
static void make_image(const spec_t *sp, uint32_t len) {
    memset(img, 0xA5, sizeof img);
    img_len = len;
    /* strings at 0x1000, entries at 0x1100, the pointer table at 0x1200 */
    uint32_t strings = 0x1000, entries = 0x1100, table = 0x1200, n = 0;
    const char *what[2] = {sp->name, sp->version};
    uint32_t ids[2] = {0x02031c86u, 0x11a9bc3au};
    /* an entry of another kind first, and a pointer to RAM, which must be passed over */
    put32(img + table + 4 * n++, 0x20001000u);
    img[entries] = 5; /* ID_AND_INT */
    img[entries + 1] = 0;
    img[entries + 2] = 'R';
    img[entries + 3] = 'P';
    put32(img + entries + 4, ids[0]);
    put32(img + table + 4 * n++, BASE + entries);
    entries += 12;
    for (unsigned k = 0; k < 2; k++) {
        if (!what[k]) continue;
        strcpy((char *)img + strings, what[k]);
        img[entries] = 6;
        img[entries + 1] = 0;
        img[entries + 2] = 'R';
        img[entries + 3] = 'P';
        put32(img + entries + 4, ids[k]);
        put32(img + entries + 8, BASE + strings);
        put32(img + table + 4 * n++, BASE + entries);
        strings += 32;
        entries += 12;
    }
    if (sp->binary_info) {
        put32(img + 0x124, 0x7188ebf2u);
        put32(img + 0x128, BASE + table);
        put32(img + 0x12c, BASE + table + 4 * n);
        put32(img + 0x130, 0x20000000u);
        put32(img + 0x134, 0xe71aa390u);
    }
    uint8_t *b = img + 0x138;
    unsigned w = 0;
    put32(b + 4 * w++, 0xffffded3u);
    put32(b + 4 * w++, 0x42u | (1u << 8) | ((uint32_t)sp->type_flags << 16));
    unsigned items = 1;
    if (sp->has_version_item) {
        put32(b + 4 * w++, 0x48u | (2u << 8));
        put32(b + 4 * w++, (uint32_t)sp->minor | ((uint32_t)sp->major << 16));
        items += 2;
    }
    put32(b + 4 * w++, 0xffu | (items << 8));
    put32(b + 4 * w++, 0); /* link: to itself */
    put32(b + 4 * w++, 0xab123579u);
}

static void put_block(uint32_t family, uint32_t addr, uint32_t no, uint32_t count, const uint8_t *data) {
    uint8_t *b = uf2 + uf2_len;
    memset(b, 0, 512);
    put32(b, 0x0A324655u);
    put32(b + 4, 0x9E5D5157u);
    put32(b + 8, 0x2000u);
    put32(b + 12, addr);
    put32(b + 16, 256);
    put32(b + 20, no);
    put32(b + 24, count);
    put32(b + 28, family);
    if (data) memcpy(b + 32, data, 256);
    put32(b + 508, 0x0AB16F30u);
    uf2_len += 512;
}

/* The image as a release's UF2: the E10 block, then the image's blocks. */
static void make_uf2(void) {
    uf2_len = 0;
    put_block(ABSOLUTE, 0x10ffff00u, 0, 2, NULL);
    uint32_t n = img_len / 256;
    for (uint32_t i = 0; i < n; i++)
        put_block(ARM_S, BASE + 256 * i, i, n, img + 256 * i);
}

static bool mem_read(void *ctx, uint32_t off, void *buf, uint32_t len) {
    (void)ctx;
    if (off > img_len || len > img_len - off) return false;
    memcpy(buf, img + off, len);
    return true;
}

static bool uf2_file_read(void *ctx, uint32_t off, void *buf, uint32_t len) {
    (void)ctx;
    if (off > uf2_len || len > uf2_len - off) return false;
    memcpy(buf, uf2 + off, len);
    return true;
}

static bool failing_read(void *ctx, uint32_t off, void *buf, uint32_t len) {
    (void)ctx;
    (void)off;
    (void)buf;
    (void)len;
    return false;
}

static fw_image_status_t identify(fw_image_info_t *info) {
    return fw_image_identify(mem_read, NULL, img_len, scratch, sizeof scratch, info);
}

/* Every block of uf2[] through a stream; *used counts the image's. */
static fw_image_status_t stream_all(uint32_t max, fw_image_stream_t *s, unsigned *used) {
    fw_image_stream_init(s, max);
    *used = 0;
    for (uint32_t at = 0; at < uf2_len; at += 512) {
        bool use = false;
        uint32_t off = 0;
        fw_image_status_t st = fw_image_stream_block(s, uf2 + at, &use, &off);
        if (st != FW_IMAGE_OK) return st;
        if (use) {
            TEST_ASSERT_EQUAL_UINT32(256u * *used, off);
            (*used)++;
        }
    }
    return FW_IMAGE_OK;
}

/* ---- versions ---- */

static void test_versions_parse_as_semver_within_what_encodes(void) {
    fw_image_version_t v;
    TEST_ASSERT_TRUE(fw_image_version_parse("1.4.1", &v));
    TEST_ASSERT_EQUAL_UINT(1, v.major);
    TEST_ASSERT_EQUAL_UINT(4, v.minor);
    TEST_ASSERT_EQUAL_UINT(1, v.patch);
    TEST_ASSERT_TRUE(fw_image_version_parse("65535.65.999", &v));
    const char *bad[] = {"",       "1",        "1.4",       "1.4.",  "1.4.1.0", "1.4.1a", " 1.4.1",
                         "1.66.0", "1.4.1000", "65536.0.0", "a.b.c", "-1.4.1",  "1..1"};
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++)
        TEST_ASSERT_FALSE_MESSAGE(fw_image_version_parse(bad[i], &v), bad[i]);
}

static void test_versions_compare_major_then_minor_then_patch(void) {
    fw_image_version_t a = {1, 4, 1}, b = {1, 4, 2}, c = {1, 5, 0}, d = {2, 0, 0};
    TEST_ASSERT_TRUE(fw_image_version_compare(&a, &b) < 0);
    TEST_ASSERT_TRUE(fw_image_version_compare(&b, &c) < 0);
    TEST_ASSERT_TRUE(fw_image_version_compare(&c, &d) < 0);
    TEST_ASSERT_TRUE(fw_image_version_compare(&d, &a) > 0);
    TEST_ASSERT_EQUAL_INT(0, fw_image_version_compare(&c, &c));
}

static void test_version_encodes_as_cmakelists_sets_it_and_keeps_the_order(void) {
    uint16_t major = 0, minor = 0;
    fw_image_version_t v = {1, 4, 1};
    fw_image_version_encode(&v, &major, &minor);
    TEST_ASSERT_EQUAL_UINT16(1, major);
    TEST_ASSERT_EQUAL_UINT16(4001, minor);
    fw_image_version_t hi = {1, 65, 999};
    fw_image_version_encode(&hi, &major, &minor);
    TEST_ASSERT_EQUAL_UINT16(65999, minor);
    fw_image_version_t p9 = {1, 4, 999}, m5 = {1, 5, 0};
    uint16_t a = 0, b = 0;
    fw_image_version_encode(&p9, &major, &a);
    fw_image_version_encode(&m5, &major, &b);
    TEST_ASSERT_TRUE(a < b); /* 1.4.999 is older than 1.5.0 to the boot ROM too */
}

/* ---- UF2 blocks ---- */

static void test_a_block_with_bad_magic_or_size_is_not_uf2(void) {
    make_image(&(spec_t){0}, 256);
    make_uf2();
    fw_image_uf2_block_t b;
    TEST_ASSERT_EQUAL(FW_IMAGE_OK, fw_image_uf2_block(uf2 + 512, &b));
    TEST_ASSERT_EQUAL_HEX32(ARM_S, b.family);
    uint8_t blk[512];
    memcpy(blk, uf2 + 512, 512);
    blk[0] ^= 1;
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_NOT_UF2, fw_image_uf2_block(blk, &b));
    memcpy(blk, uf2 + 512, 512);
    blk[511] ^= 1; /* the end magic */
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_NOT_UF2, fw_image_uf2_block(blk, &b));
    memcpy(blk, uf2 + 512, 512);
    put32(blk + 16, 477); /* more data than a block holds */
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_NOT_UF2, fw_image_uf2_block(blk, &b));
    memcpy(blk, uf2 + 512, 512);
    put32(blk + 20, 1); /* block 1 of 1 */
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_NOT_UF2, fw_image_uf2_block(blk, &b));
    memcpy(blk, uf2 + 512, 512);
    put32(blk + 8, 0); /* no family ID */
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_FAMILY, fw_image_uf2_block(blk, &b));
}

/* ---- the stream ---- */

static void test_a_release_shaped_file_streams_whole_skipping_the_e10_block(void) {
    make_image(&(spec_t){0}, 8 * 256);
    make_uf2();
    fw_image_stream_t s;
    unsigned used = 0;
    TEST_ASSERT_EQUAL(FW_IMAGE_OK, stream_all(8 * 256, &s, &used));
    TEST_ASSERT_EQUAL_UINT(8, used);
    TEST_ASSERT_TRUE(fw_image_stream_done(&s));
    TEST_ASSERT_EQUAL_UINT32(2048, fw_image_stream_size(&s));
}

static void test_a_file_cut_short_is_not_done(void) {
    make_image(&(spec_t){0}, 8 * 256);
    make_uf2();
    uf2_len -= 512;
    fw_image_stream_t s;
    unsigned used = 0;
    TEST_ASSERT_EQUAL(FW_IMAGE_OK, stream_all(IMG_MAX, &s, &used));
    TEST_ASSERT_EQUAL_UINT(7, used);
    TEST_ASSERT_FALSE(fw_image_stream_done(&s));
}

static void test_an_image_bigger_than_the_slot_is_refused_at_its_first_block(void) {
    make_image(&(spec_t){0}, 8 * 256);
    make_uf2();
    fw_image_stream_t s;
    unsigned used = 0;
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_SIZE, stream_all(8 * 256 - 1, &s, &used));
    TEST_ASSERT_EQUAL_UINT(0, used);
}

static void test_blocks_out_of_order_missing_or_repeated_are_refused(void) {
    fw_image_stream_t s;
    unsigned used = 0;
    make_image(&(spec_t){0}, 4 * 256);
    make_uf2();
    memcpy(uf2 + 2 * 512, uf2 + 3 * 512, 512); /* block 1 is missing, block 2 twice */
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_ORDER, stream_all(IMG_MAX, &s, &used));
    make_uf2();
    memcpy(uf2 + 3 * 512, uf2 + 2 * 512, 512); /* block 1 twice */
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_ORDER, stream_all(IMG_MAX, &s, &used));
    make_uf2();
    put32(uf2 + 2 * 512 + 12, BASE + 0x1000); /* block 1 somewhere else */
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_ORDER, stream_all(IMG_MAX, &s, &used));
    make_uf2();
    put32(uf2 + 2 * 512 + 24, 5); /* the count changes */
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_ORDER, stream_all(IMG_MAX, &s, &used));
    make_uf2();
    put32(uf2 + 2 * 512 + 16, 128); /* half a block's data */
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_ORDER, stream_all(IMG_MAX, &s, &used));
    make_uf2();
    memcpy(uf2 + uf2_len, uf2 + uf2_len - 512, 512); /* the last again, after the last */
    uf2_len += 512;
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_ORDER, stream_all(IMG_MAX, &s, &used));
}

static void test_an_image_not_from_the_flash_start_is_refused(void) {
    uf2_len = 0;
    put_block(ARM_S, BASE + 0x2000, 0, 1, NULL); /* an absolute address in a partition's family */
    fw_image_stream_t s;
    unsigned used = 0;
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_ORDER, stream_all(IMG_MAX, &s, &used));
}

static void test_another_family_is_refused(void) {
    uf2_len = 0;
    put_block(RISCV, BASE, 0, 1, NULL);
    fw_image_stream_t s;
    unsigned used = 0;
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_FAMILY, stream_all(IMG_MAX, &s, &used));
    uf2_len = 0;
    put_block(0xe48bff56u, BASE, 0, 1, NULL); /* the RP2040's */
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_FAMILY, stream_all(IMG_MAX, &s, &used));
}

/* ---- what the image is ---- */

static void test_our_image_is_identified_with_its_version(void) {
    spec_t sp = ours();
    make_image(&sp, 8192);
    fw_image_info_t info;
    TEST_ASSERT_EQUAL(FW_IMAGE_OK, identify(&info));
    TEST_ASSERT_EQUAL_STRING("1.5.2", info.version);
    TEST_ASSERT_EQUAL_UINT(1, info.v.major);
    TEST_ASSERT_EQUAL_UINT(5, info.v.minor);
    TEST_ASSERT_EQUAL_UINT(2, info.v.patch);
}

static void test_it_is_identified_through_its_uf2_file(void) {
    spec_t sp = ours();
    make_image(&sp, 8192);
    make_uf2();
    fw_image_uf2_reader_t r = {uf2_file_read, NULL, 1};
    fw_image_info_t info;
    TEST_ASSERT_EQUAL(FW_IMAGE_OK, fw_image_identify(fw_image_uf2_read, &r, img_len, scratch, sizeof scratch, &info));
    TEST_ASSERT_EQUAL_STRING("1.5.2", info.version);
    uint8_t got[300];
    TEST_ASSERT_TRUE(fw_image_uf2_read(&r, 0x1f0, got, sizeof got)); /* across a block's end */
    TEST_ASSERT_EQUAL_HEX8_ARRAY(img + 0x1f0, got, sizeof got);
    TEST_ASSERT_FALSE(fw_image_uf2_read(&r, img_len - 8, got, 16)); /* past the file's end */
}

static void test_another_programs_image_is_not_ours(void) {
    spec_t sp = ours();
    sp.name = "blink";
    make_image(&sp, 8192);
    fw_image_info_t info;
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_NOT_OURS, identify(&info));
    sp.name = "RMFloppyEmulatorX";
    make_image(&sp, 8192);
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_NOT_OURS, identify(&info));
    sp.name = NULL;
    make_image(&sp, 8192);
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_NOT_OURS, identify(&info));
}

static void test_an_image_without_binary_info_is_not_ours(void) {
    spec_t sp = ours();
    sp.binary_info = false;
    make_image(&sp, 8192);
    fw_image_info_t info;
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_NOT_OURS, identify(&info));
}

static void test_an_image_for_risc_v_or_not_an_executable_is_not_ours(void) {
    spec_t sp = ours();
    sp.type_flags = (uint16_t)((TYPE_EXE_ARM_RP2350 & ~0x0700u) | 0x0100u | TBYB); /* CPU RISC-V */
    make_image(&sp, 8192);
    fw_image_info_t info;
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_NOT_OURS, identify(&info));
    sp.type_flags = (uint16_t)((TYPE_EXE_ARM_RP2350 & ~0x000fu) | 0x0002u | TBYB); /* a data image */
    make_image(&sp, 8192);
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_NOT_OURS, identify(&info));
    sp.type_flags = (uint16_t)((TYPE_EXE_ARM_RP2350 & ~0x7000u) | TBYB); /* chip RP2040 */
    make_image(&sp, 8192);
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_NOT_OURS, identify(&info));
}

static void test_an_image_not_marked_try_before_you_buy_is_refused(void) {
    spec_t sp = ours();
    sp.type_flags = TYPE_EXE_ARM_RP2350;
    make_image(&sp, 8192);
    fw_image_info_t info;
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_NO_TBYB, identify(&info));
}

static void test_a_version_missing_unreadable_or_disagreeing_is_refused(void) {
    fw_image_info_t info;
    spec_t sp = ours();
    sp.minor = 5001; /* says 1.5.1, its string 1.5.2 */
    make_image(&sp, 8192);
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_VERSION, identify(&info));
    sp = ours();
    sp.has_version_item = false;
    make_image(&sp, 8192);
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_VERSION, identify(&info));
    sp = ours();
    sp.version = "1.5";
    make_image(&sp, 8192);
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_VERSION, identify(&info));
    sp = ours();
    sp.version = NULL;
    make_image(&sp, 8192);
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_VERSION, identify(&info));
}

static void test_a_read_that_fails_says_so(void) {
    fw_image_info_t info;
    TEST_ASSERT_EQUAL(FW_IMAGE_ERR_IO, fw_image_identify(failing_read, NULL, 8192, scratch, sizeof scratch, &info));
}

static void test_a_small_image_is_read_only_as_far_as_it_goes(void) {
    spec_t sp = ours();
    make_image(&sp, 0x1300); /* its binary info at 0x1000-0x1210: under 4 KB further on is all there is */
    fw_image_info_t info;
    TEST_ASSERT_EQUAL(FW_IMAGE_OK, identify(&info));
    img_len = 0x1208; /* cuts off the pointer table's end */
    TEST_ASSERT_NOT_EQUAL(FW_IMAGE_OK, identify(&info));
}

/* ---- names ---- */

static void test_release_names_are_offered_as_updates(void) {
    TEST_ASSERT_TRUE(fw_image_is_update_name("rmfloppyemulator-1.5.0.uf2"));
    TEST_ASSERT_TRUE(fw_image_is_update_name("RMFLOPPYEMULATOR-1.5.0.UF2"));
    TEST_ASSERT_TRUE(fw_image_is_update_name("rmfloppyemulator-x.uf2"));
    TEST_ASSERT_FALSE(fw_image_is_update_name("rmfloppyemulator.uf2"));
    TEST_ASSERT_FALSE(fw_image_is_update_name("rmfloppyemulator-1.5.0.elf"));
    TEST_ASSERT_FALSE(fw_image_is_update_name("rmfloppyemulator-1.5.0.uf2.txt"));
    TEST_ASSERT_FALSE(fw_image_is_update_name("old-rmfloppyemulator-1.5.0.uf2"));
    TEST_ASSERT_FALSE(fw_image_is_update_name(""));
}

static void test_every_status_has_words_for_the_menu(void) {
    for (int st = FW_IMAGE_OK; st <= FW_IMAGE_ERR_IO; st++)
        TEST_ASSERT_NOT_EQUAL(0, strcmp("?", fw_image_status_text((fw_image_status_t)st)));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_versions_parse_as_semver_within_what_encodes);
    RUN_TEST(test_versions_compare_major_then_minor_then_patch);
    RUN_TEST(test_version_encodes_as_cmakelists_sets_it_and_keeps_the_order);
    RUN_TEST(test_a_block_with_bad_magic_or_size_is_not_uf2);
    RUN_TEST(test_a_release_shaped_file_streams_whole_skipping_the_e10_block);
    RUN_TEST(test_a_file_cut_short_is_not_done);
    RUN_TEST(test_an_image_bigger_than_the_slot_is_refused_at_its_first_block);
    RUN_TEST(test_blocks_out_of_order_missing_or_repeated_are_refused);
    RUN_TEST(test_an_image_not_from_the_flash_start_is_refused);
    RUN_TEST(test_another_family_is_refused);
    RUN_TEST(test_our_image_is_identified_with_its_version);
    RUN_TEST(test_it_is_identified_through_its_uf2_file);
    RUN_TEST(test_another_programs_image_is_not_ours);
    RUN_TEST(test_an_image_without_binary_info_is_not_ours);
    RUN_TEST(test_an_image_for_risc_v_or_not_an_executable_is_not_ours);
    RUN_TEST(test_an_image_not_marked_try_before_you_buy_is_refused);
    RUN_TEST(test_a_version_missing_unreadable_or_disagreeing_is_refused);
    RUN_TEST(test_a_read_that_fails_says_so);
    RUN_TEST(test_a_small_image_is_read_only_as_far_as_it_goes);
    RUN_TEST(test_release_names_are_offered_as_updates);
    RUN_TEST(test_every_status_has_words_for_the_menu);
    return UNITY_END();
}
