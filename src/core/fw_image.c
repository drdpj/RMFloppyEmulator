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
 * A firmware update's UF2 file and image: see fw_image.h. The layouts are from the UF2 specification
 * (github.com/microsoft/uf2), the RP2350 datasheet (5.9, "Metadata block details": blocks, items, IMAGE_TYPE and
 * VERSION) and the Pico SDK's pico_binary_info (structure.h, defs.h; the header crt0.S puts after the vector table).
 */
#include "core/fw_image.h"

#include "core/bytes.h"
#include "core/rmfe_assert.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

/* UF2 */
#define UF2_MAGIC_START0     0x0A324655u
#define UF2_MAGIC_START1     0x9E5D5157u
#define UF2_MAGIC_END        0x0AB16F30u
#define UF2_FLAG_NOT_MAIN    0x00000001u /* not for the main flash: skipped */
#define UF2_FLAG_FAMILY      0x00002000u /* the file size field holds a family ID */
#define UF2_DATA_OFFSET      32u
#define UF2_DATA_MAX         476u
#define UF2_MAGIC_END_OFFSET 508u

/* Metadata blocks (RP2350 datasheet 5.9.1, 5.9.2) */
#define PICOBIN_MARKER_START    0xffffded3u
#define PICOBIN_MARKER_END      0xab123579u
#define PICOBIN_ITEM_IMAGE_TYPE 0x42u
#define PICOBIN_ITEM_VERSION    0x48u
#define PICOBIN_ITEM_LAST       0xffu
#define PICOBIN_ITEM_2BS        0x80u /* the item's size is two bytes */
#define IMAGE_TYPE_BITS         0x000fu
#define IMAGE_TYPE_EXE          0x0001u
#define IMAGE_TYPE_CPU_BITS     0x0700u
#define IMAGE_TYPE_CPU_ARM      0x0000u
#define IMAGE_TYPE_CHIP_BITS    0x7000u
#define IMAGE_TYPE_CHIP_RP2350  0x1000u
#define IMAGE_TYPE_TBYB         0x8000u

/* Binary info (pico_binary_info) */
#define BI_MARKER_START       0x7188ebf2u
#define BI_MARKER_END         0xe71aa390u
#define BI_HEADER_MIN         20u /* its five words */
#define BI_TYPE_ID_AND_STRING 6u
#define BI_TAG_RP             0x5052u /* BINARY_INFO_MAKE_TAG('R', 'P') */
#define BI_ID_PROGRAM_NAME    0x02031c86u
#define BI_ID_VERSION_STRING  0x11a9bc3au
#define BI_ENTRIES_MAX        256u /* far more than the firmware has: a bound for a damaged file */
#define BI_NAME_MAX           32u

#define VERSION_MINOR_MAX 65u /* Y * 1000 + Z must fit in 16 bits */
#define VERSION_PATCH_MAX 999u
#define VERSION_MAJOR_MAX 65535u

const char *fw_image_status_text(fw_image_status_t st) {
    switch (st) {
        case FW_IMAGE_OK:
            return "ok";
        case FW_IMAGE_ERR_NOT_UF2:
            return "not a UF2 file";
        case FW_IMAGE_ERR_FAMILY:
            return "not for the Pico 2";
        case FW_IMAGE_ERR_ORDER:
            return "the UF2 file is damaged";
        case FW_IMAGE_ERR_SIZE:
            return "too big";
        case FW_IMAGE_ERR_INCOMPLETE:
            return "the UF2 file is cut short";
        case FW_IMAGE_ERR_NOT_OURS:
            return "not RMFloppyEmulator firmware";
        case FW_IMAGE_ERR_NO_TBYB:
            return "too old to install this way";
        case FW_IMAGE_ERR_VERSION:
            return "its version is unreadable";
        case FW_IMAGE_ERR_IO:
            return "can't read it";
    }
    return "?";
}

/* ---- versions ------------------------------------------------------------------------------------------------- */

/* A decimal number of at most max, at *s; *s moves past it. */
static bool number(const char **s, unsigned max, unsigned *out) {
    const char *p = *s;
    unsigned long v = 0;
    if (!isdigit((unsigned char)*p)) return false;
    while (isdigit((unsigned char)*p)) {
        v = v * 10u + (unsigned long)(*p - '0');
        if (v > max) return false;
        p++;
    }
    *out = (unsigned)v;
    *s = p;
    return true;
}

bool fw_image_version_parse(const char *s, fw_image_version_t *v) {
    RMFE_ASSERT(s && v);
    fw_image_version_t r;
    if (!number(&s, VERSION_MAJOR_MAX, &r.major) || *s++ != '.') return false;
    if (!number(&s, VERSION_MINOR_MAX, &r.minor) || *s++ != '.') return false;
    if (!number(&s, VERSION_PATCH_MAX, &r.patch) || *s != '\0') return false;
    *v = r;
    return true;
}

int fw_image_version_compare(const fw_image_version_t *a, const fw_image_version_t *b) {
    RMFE_ASSERT(a && b);
    if (a->major != b->major) return a->major < b->major ? -1 : 1;
    if (a->minor != b->minor) return a->minor < b->minor ? -1 : 1;
    if (a->patch != b->patch) return a->patch < b->patch ? -1 : 1;
    return 0;
}

void fw_image_version_encode(const fw_image_version_t *v, uint16_t *major, uint16_t *minor) {
    RMFE_ASSERT(v && major && minor);
    RMFE_ASSERT(v->major <= VERSION_MAJOR_MAX && v->minor <= VERSION_MINOR_MAX && v->patch <= VERSION_PATCH_MAX);
    *major = (uint16_t)v->major;
    *minor = (uint16_t)(v->minor * 1000u + v->patch);
}

/* ---- the UF2 file ------------------------------------------------------------------------------------------------ */

fw_image_status_t fw_image_uf2_block(const uint8_t blk[FW_IMAGE_UF2_BLOCK], fw_image_uf2_block_t *out) {
    RMFE_ASSERT(blk && out);
    if (bytes_get_le32(blk) != UF2_MAGIC_START0 || bytes_get_le32(blk + 4) != UF2_MAGIC_START1 ||
        bytes_get_le32(blk + UF2_MAGIC_END_OFFSET) != UF2_MAGIC_END) {
        return FW_IMAGE_ERR_NOT_UF2;
    }
    out->flags = bytes_get_le32(blk + 8);
    out->target_addr = bytes_get_le32(blk + 12);
    out->payload_size = bytes_get_le32(blk + 16);
    out->block_no = bytes_get_le32(blk + 20);
    out->num_blocks = bytes_get_le32(blk + 24);
    out->family = bytes_get_le32(blk + 28);
    if (out->payload_size > UF2_DATA_MAX || out->num_blocks == 0 || out->block_no >= out->num_blocks) {
        return FW_IMAGE_ERR_NOT_UF2;
    }
    if (!(out->flags & UF2_FLAG_FAMILY)) return FW_IMAGE_ERR_FAMILY; /* no family: an RP2040's old UF2s */
    return FW_IMAGE_OK;
}

void fw_image_stream_init(fw_image_stream_t *s, uint32_t max_size) {
    RMFE_ASSERT(s);
    memset(s, 0, sizeof *s);
    s->max_size = max_size;
}

fw_image_status_t fw_image_stream_block(fw_image_stream_t *s, const uint8_t blk[FW_IMAGE_UF2_BLOCK], bool *use,
                                        uint32_t *offset) {
    RMFE_ASSERT(s && blk && use && offset);
    *use = false;
    fw_image_uf2_block_t b;
    fw_image_status_t st = fw_image_uf2_block(blk, &b);
    if (st != FW_IMAGE_OK) return st;
    if (b.family == FW_IMAGE_FAMILY_ABSOLUTE || (b.flags & UF2_FLAG_NOT_MAIN)) return FW_IMAGE_OK; /* E10's block */
    if (b.family != FW_IMAGE_FAMILY_RP2350_ARM_S) return FW_IMAGE_ERR_FAMILY;
    if (!s->started) {
        if ((uint64_t)b.num_blocks * FW_IMAGE_UF2_PAYLOAD > s->max_size) return FW_IMAGE_ERR_SIZE;
        s->num_blocks = b.num_blocks;
        s->started = true;
    }
    if (s->next_block >= s->num_blocks) return FW_IMAGE_ERR_ORDER; /* more after the last */
    uint32_t want_addr = FW_IMAGE_FLASH_BASE + s->next_block * FW_IMAGE_UF2_PAYLOAD;
    if (b.num_blocks != s->num_blocks || b.block_no != s->next_block || b.payload_size != FW_IMAGE_UF2_PAYLOAD ||
        b.target_addr != want_addr) {
        return FW_IMAGE_ERR_ORDER;
    }
    *offset = s->next_block * FW_IMAGE_UF2_PAYLOAD;
    *use = true;
    s->next_block++;
    return FW_IMAGE_OK;
}

bool fw_image_stream_done(const fw_image_stream_t *s) {
    RMFE_ASSERT(s);
    return s->started && s->next_block == s->num_blocks;
}

uint32_t fw_image_stream_size(const fw_image_stream_t *s) {
    RMFE_ASSERT(s);
    return s->num_blocks * FW_IMAGE_UF2_PAYLOAD;
}

bool fw_image_uf2_read(void *reader, uint32_t offset, void *buf, uint32_t len) {
    const fw_image_uf2_reader_t *r = reader;
    RMFE_ASSERT(r && r->read_file && (buf || !len));
    uint8_t *out = buf;
    while (len) {
        uint32_t block = r->first_block + offset / FW_IMAGE_UF2_PAYLOAD, in = offset % FW_IMAGE_UF2_PAYLOAD;
        uint32_t n = FW_IMAGE_UF2_PAYLOAD - in < len ? FW_IMAGE_UF2_PAYLOAD - in : len;
        if (!r->read_file(r->ctx, block * FW_IMAGE_UF2_BLOCK + UF2_DATA_OFFSET + in, out, n)) return false;
        out += n;
        offset += n;
        len -= n;
    }
    return true;
}

/* ---- what the image is ------------------------------------------------------------------------------------------- */

typedef struct {
    bool found; /* an IMAGE_DEF: a block with an IMAGE_TYPE item */
    uint16_t type_flags;
    bool has_version;
    uint16_t major, minor;
} image_def_t;

/* The block starting at p (n bytes from it to the end of what was read), if it is a whole one: its items into *d
 * if it has an IMAGE_TYPE item. Returns its length in bytes, or 0 if it isn't a block. */
static size_t parse_block(const uint8_t *p, size_t n, image_def_t *d) {
    image_def_t got = {0};
    size_t at = 4; /* past the start marker */
    for (;;) {
        if (at + 4 > n) return 0;
        uint32_t hdr = bytes_get_le32(p + at);
        unsigned type = hdr & 0xffu;
        size_t words = (type & PICOBIN_ITEM_2BS) ? (hdr >> 8) & 0xffffu : (hdr >> 8) & 0xffu;
        if (type == PICOBIN_ITEM_LAST) {
            /* then the link to the next block, and the end marker */
            if (at + 12 > n || bytes_get_le32(p + at + 8) != PICOBIN_MARKER_END) return 0;
            if (got.found) *d = got;
            return at + 12;
        }
        if (words == 0 || at + words * 4 > n) return 0;
        if (type == PICOBIN_ITEM_IMAGE_TYPE) {
            got.found = true;
            got.type_flags = (uint16_t)(hdr >> 16);
        } else if (type == PICOBIN_ITEM_VERSION && words >= 2) {
            uint32_t v = bytes_get_le32(p + at + 4); /* minor, then major (embedded_start_block.inc.S) */
            got.has_version = true;
            got.minor = (uint16_t)(v & 0xffffu);
            got.major = (uint16_t)(v >> 16);
        }
        at += words * 4;
    }
}

/* The first IMAGE_DEF in the first n bytes. */
static bool find_image_def(const uint8_t *p, size_t n, image_def_t *d) {
    memset(d, 0, sizeof *d);
    for (size_t at = 0; at + 4 <= n; at += 4) {
        if (bytes_get_le32(p + at) != PICOBIN_MARKER_START) continue;
        size_t len = parse_block(p + at, n - at, d);
        if (d->found) return true;
        if (len) at += len - 4;
    }
    return false;
}

/* A NUL-terminated string of the image at the runtime address addr, into out (cap bytes); false if it isn't in
 * the image or doesn't end within cap. */
static bool read_string(fw_image_read_fn read, void *ctx, uint32_t size, uint32_t addr, char *out, size_t cap) {
    if (addr < FW_IMAGE_FLASH_BASE || addr - FW_IMAGE_FLASH_BASE >= size) return false;
    uint32_t off = addr - FW_IMAGE_FLASH_BASE;
    for (size_t i = 0; i < cap; i++) {
        if (off + i >= size || !read(ctx, off + (uint32_t)i, &out[i], 1)) return false;
        if (out[i] == '\0') return true;
    }
    return false;
}

/* The program's name and version string from the binary info, into name and version: false if either is missing.
 * Its entries are pointers, at run time, to entries in the image; those that point elsewhere (to RAM) are skipped. */
static fw_image_status_t binary_info(fw_image_read_fn read, void *ctx, uint32_t size, const uint8_t *head, size_t n,
                                     char name[BI_NAME_MAX], char version[FW_IMAGE_VERSION_MAX]) {
    /* crt0.S says the first 256 bytes, but the RP2350's longer vector table puts it later (0x124 in 1.4.1): the whole
     * first 4 KB is searched, as for the IMAGE_DEF */
    uint32_t start = 0, end = 0;
    bool header = false;
    for (size_t at = 0; at + BI_HEADER_MIN <= n && !header; at += 4) {
        if (bytes_get_le32(head + at) == BI_MARKER_START && bytes_get_le32(head + at + 16) == BI_MARKER_END) {
            start = bytes_get_le32(head + at + 4);
            end = bytes_get_le32(head + at + 8);
            header = true;
        }
    }
    if (!header || end < start || (end - start) % 4 || (end - start) / 4 > BI_ENTRIES_MAX ||
        start < FW_IMAGE_FLASH_BASE || end - FW_IMAGE_FLASH_BASE > size) {
        return FW_IMAGE_ERR_NOT_OURS;
    }
    bool have_name = false, have_version = false;
    for (uint32_t p = start; p < end; p += 4) {
        uint8_t w[4], e[12];
        if (!read(ctx, p - FW_IMAGE_FLASH_BASE, w, 4)) return FW_IMAGE_ERR_IO;
        uint32_t entry = bytes_get_le32(w);
        if (entry < FW_IMAGE_FLASH_BASE || entry - FW_IMAGE_FLASH_BASE > size - sizeof e) continue;
        if (!read(ctx, entry - FW_IMAGE_FLASH_BASE, e, sizeof e)) return FW_IMAGE_ERR_IO;
        if (bytes_get_le16(e) != BI_TYPE_ID_AND_STRING || bytes_get_le16(e + 2) != BI_TAG_RP) continue;
        uint32_t id = bytes_get_le32(e + 4), str = bytes_get_le32(e + 8);
        if (id == BI_ID_PROGRAM_NAME && !have_name) {
            have_name = read_string(read, ctx, size, str, name, BI_NAME_MAX);
        } else if (id == BI_ID_VERSION_STRING && !have_version) {
            have_version = read_string(read, ctx, size, str, version, FW_IMAGE_VERSION_MAX);
        }
    }
    if (!have_name) return FW_IMAGE_ERR_NOT_OURS;
    return have_version ? FW_IMAGE_OK : FW_IMAGE_ERR_VERSION;
}

fw_image_status_t fw_image_identify(fw_image_read_fn read, void *ctx, uint32_t size, uint8_t *scratch, size_t cap,
                                    fw_image_info_t *out) {
    RMFE_ASSERT(read && scratch && cap >= FW_IMAGE_SCAN_BYTES && out);
    memset(out, 0, sizeof *out);
    size_t n = size < FW_IMAGE_SCAN_BYTES ? size : FW_IMAGE_SCAN_BYTES;
    if (n < BI_HEADER_MIN) return FW_IMAGE_ERR_NOT_OURS;
    if (!read(ctx, 0, scratch, (uint32_t)n)) return FW_IMAGE_ERR_IO;

    char name[BI_NAME_MAX], version[FW_IMAGE_VERSION_MAX];
    fw_image_status_t st = binary_info(read, ctx, size, scratch, n, name, version);
    if (st == FW_IMAGE_ERR_NOT_OURS || (st == FW_IMAGE_OK && strcmp(name, FW_IMAGE_NAME) != 0)) {
        return FW_IMAGE_ERR_NOT_OURS;
    }
    if (st != FW_IMAGE_OK) return st;

    image_def_t d;
    if (!find_image_def(scratch, n, &d) || (d.type_flags & IMAGE_TYPE_BITS) != IMAGE_TYPE_EXE ||
        (d.type_flags & IMAGE_TYPE_CPU_BITS) != IMAGE_TYPE_CPU_ARM ||
        (d.type_flags & IMAGE_TYPE_CHIP_BITS) != IMAGE_TYPE_CHIP_RP2350) {
        return FW_IMAGE_ERR_NOT_OURS;
    }
    if (!(d.type_flags & IMAGE_TYPE_TBYB)) return FW_IMAGE_ERR_NO_TBYB;

    fw_image_version_t v;
    uint16_t major = 0, minor = 0;
    if (!fw_image_version_parse(version, &v)) return FW_IMAGE_ERR_VERSION;
    fw_image_version_encode(&v, &major, &minor);
    if (!d.has_version || d.major != major || d.minor != minor) return FW_IMAGE_ERR_VERSION;

    snprintf(out->version, sizeof out->version, "%s", version);
    out->v = v;
    return FW_IMAGE_OK;
}

bool fw_image_is_update_name(const char *name) {
    RMFE_ASSERT(name);
    static const char prefix[] = "rmfloppyemulator-", suffix[] = ".uf2";
    size_t len = strlen(name), np = sizeof prefix - 1u, ns = sizeof suffix - 1u;
    if (len < np + ns) return false;
    for (size_t i = 0; i < np; i++) {
        if (tolower((unsigned char)name[i]) != prefix[i]) return false;
    }
    for (size_t i = 0; i < ns; i++) {
        if (tolower((unsigned char)name[len - ns + i]) != suffix[i]) return false;
    }
    return true;
}
