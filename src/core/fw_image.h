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
 * A firmware update from the SD card (docs/firmware.md, "From the SD card"): reading a release's UF2 file, and
 * deciding whether it is this unit's firmware and which version.
 *
 * UF2 (Microsoft's format, github.com/microsoft/uf2): 512-byte blocks, each with its flash address, block number,
 * block count and family ID, and here 256 bytes of data. A release UF2 for the RP2350 starts with one block of the
 * "absolute" family that picotool adds for the chip's erratum E10, which is skipped, then the image's blocks in order
 * from the flash's start (0x10000000, where the image runs, whichever slot it is stored in: RP2350 datasheet 5.1.19).
 *
 * The image itself says what it is, in its first 4 KB: the IMAGE_DEF block the boot ROM reads (RP2350 datasheet
 * 5.9: its IMAGE_TYPE item, with the try-before-you-buy flag, and its VERSION item, by which the boot ROM picks the
 * newer of the two slots), and the SDK's binary info (pico_binary_info: the program's name and version string, as
 * picotool info shows them). The unit installs only an image named FW_IMAGE_NAME, for the RP2350's Arm cores, marked
 * try-before-you-buy (so the boot ROM goes back to the old firmware if the new one doesn't start), whose VERSION item
 * is its version string encoded as fw_image_version_encode() does, and as CMakeLists.txt sets it.
 */
#ifndef RMFE_CORE_FW_IMAGE_H
#define RMFE_CORE_FW_IMAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FW_IMAGE_UF2_BLOCK           512u
#define FW_IMAGE_UF2_PAYLOAD         256u        /* data bytes a block, as picotool writes them */
#define FW_IMAGE_UF2_DATA_OFFSET     32u         /* where a block's data starts (the UF2 specification) */
#define FW_IMAGE_FLASH_BASE          0x10000000u /* the runtime address of an image's first byte */
#define FW_IMAGE_FAMILY_RP2350_ARM_S 0xe48bff59u /* RP2350 datasheet, table 469 */
#define FW_IMAGE_FAMILY_ABSOLUTE     0xe48bff57u
#define FW_IMAGE_SCAN_BYTES          4096u /* the IMAGE_DEF and the binary info header are in the first 4 KB */
#define FW_IMAGE_NAME                "RMFloppyEmulator" /* its binary info's program name (CMakeLists.txt) */
#define FW_IMAGE_VERSION_MAX         16u                /* "65535.65.999" and its NUL */

typedef enum {
    FW_IMAGE_OK = 0,
    FW_IMAGE_ERR_NOT_UF2,    /* a block isn't a UF2 block */
    FW_IMAGE_ERR_FAMILY,     /* for another chip, or the RP2350's RISC-V cores */
    FW_IMAGE_ERR_ORDER,      /* blocks missing, repeated or out of order, or not 256 bytes each from 0x10000000 */
    FW_IMAGE_ERR_SIZE,       /* bigger than the slot */
    FW_IMAGE_ERR_INCOMPLETE, /* the file ends before its last block */
    FW_IMAGE_ERR_NOT_OURS,   /* not RMFloppyEmulator firmware for the RP2350's Arm cores */
    FW_IMAGE_ERR_NO_TBYB,    /* not marked try-before-you-buy */
    FW_IMAGE_ERR_VERSION,    /* no version, one that can't be read, or an IMAGE_DEF version that disagrees */
    FW_IMAGE_ERR_IO,         /* the read callback failed */
} fw_image_status_t;

/* A few words for the menu and the console: "not a UF2 file", ... */
const char *fw_image_status_text(fw_image_status_t st);

/* ---- versions ------------------------------------------------------------------------------------------------- */

typedef struct {
    unsigned major, minor, patch;
} fw_image_version_t;

/* "X.Y.Z" (core/version.h's RMFE_VERSION, or an image's version string): false if it isn't one, or can't be
 * encoded (fw_image_version_encode). */
bool fw_image_version_parse(const char *s, fw_image_version_t *v);

/* <0, 0 or >0 as a is older than, the same as, or newer than b. */
int fw_image_version_compare(const fw_image_version_t *a, const fw_image_version_t *b);

/* The IMAGE_DEF's VERSION item for X.Y.Z, as CMakeLists.txt sets it (pico_set_binary_version): major X, minor
 * Y * 1000 + Z, so the boot ROM's comparison (major, then minor) orders releases as semver does. Y is at most 65 and
 * Z at most 999 (fw_image_version_parse refuses others). */
void fw_image_version_encode(const fw_image_version_t *v, uint16_t *major, uint16_t *minor);

/* ---- the UF2 file, block by block ------------------------------------------------------------------------------- */

typedef struct {
    uint32_t flags, target_addr, payload_size, block_no, num_blocks, family;
} fw_image_uf2_block_t;

/* One 512-byte block's header: its magic numbers checked, and the family ID that it must have. */
fw_image_status_t fw_image_uf2_block(const uint8_t blk[FW_IMAGE_UF2_BLOCK], fw_image_uf2_block_t *out);

typedef struct {
    uint32_t max_size;   /* the slot's bytes */
    uint32_t num_blocks; /* the image's, once its first block has come */
    uint32_t next_block; /* the image block expected next */
    bool started;
} fw_image_stream_t;

/* Reads a UF2's blocks in file order, for an image of at most max_size bytes. */
void fw_image_stream_init(fw_image_stream_t *s, uint32_t max_size);

/* The next block of the file. *use: true if it is the image's, its 256 bytes (blk + 32) at *offset from the image's
 * start; false for one to skip (the absolute family's). Any error is the file's, and final. */
fw_image_status_t fw_image_stream_block(fw_image_stream_t *s, const uint8_t blk[FW_IMAGE_UF2_BLOCK], bool *use,
                                        uint32_t *offset);

/* Every block of the image has come; and its size in bytes (whole blocks). */
bool fw_image_stream_done(const fw_image_stream_t *s);
uint32_t fw_image_stream_size(const fw_image_stream_t *s);

/* ---- what the image is ------------------------------------------------------------------------------------------ */

/* len bytes of the image at offset (from its first byte, 0x10000000 at run time) into buf; false if it can't. */
typedef bool (*fw_image_read_fn)(void *ctx, uint32_t offset, void *buf, uint32_t len);

typedef struct {
    char version[FW_IMAGE_VERSION_MAX]; /* its version string, as the menu shows it */
    fw_image_version_t v;
} fw_image_info_t;

/* Whether the image (size bytes, read through read) is firmware the unit installs (see above), and its version.
 * scratch (cap bytes, at least FW_IMAGE_SCAN_BYTES) is the caller's: nothing big goes on the stack. */
fw_image_status_t fw_image_identify(fw_image_read_fn read, void *ctx, uint32_t size, uint8_t *scratch, size_t cap,
                                    fw_image_info_t *out);

/* Reading an image straight out of its UF2 file, for fw_image_identify: read_file reads the file, and first_block
 * is the file's block that holds the image's first 256 bytes (after any skipped). Pass a fw_image_uf2_reader_t as
 * ctx and fw_image_uf2_read as the read function. */
typedef struct {
    fw_image_read_fn read_file;
    void *ctx;
    uint32_t first_block;
} fw_image_uf2_reader_t;
bool fw_image_uf2_read(void *reader, uint32_t offset, void *buf, uint32_t len);

/* A file the unit offers as an update: "rmfloppyemulator-<anything>.uf2", as a release names it, case ignored. */
bool fw_image_is_update_name(const char *name);

#endif
