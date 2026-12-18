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
 * fwinfo: what the unit would make of a firmware UF2 on its SD card (core/fw_image.h): whether it reads whole, and
 * whether it is RMFloppyEmulator firmware it would install, with its version. A release's UF2 must pass.
 *
 * usage: fwinfo FILE.uf2 [SLOT_BYTES]   (default 1572864, the slots of src/pico/partitions.json)
 * Exit status 0 if the unit would install it, 1 if not, 2 for a usage or file error.
 */
#include "core/fw_image.h"
#include "core/rmfe_assert.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Noreturn void rmfe_assert_fail(const char *file, int line, const char *expr) {
    fprintf(stderr, "fwinfo: assertion failed: %s (%s:%d)\n", expr, file, line);
    abort();
}

static bool file_read(void *ctx, uint32_t offset, void *buf, uint32_t len) {
    FILE *f = ctx;
    return fseek(f, (long)offset, SEEK_SET) == 0 && fread(buf, 1, len, f) == len;
}

int main(int argc, char **argv) {
    if (argc < 2 || argc > 3) {
        fprintf(stderr, "usage: fwinfo FILE.uf2 [SLOT_BYTES]\n");
        return 2;
    }
    uint32_t slot = argc == 3 ? (uint32_t)strtoul(argv[2], NULL, 0) : 1572864u;
    FILE *f = fopen(argv[1], "rb");
    if (!f) {
        perror(argv[1]);
        return 2;
    }
    static uint8_t blk[FW_IMAGE_UF2_BLOCK], scratch[FW_IMAGE_SCAN_BYTES];
    fw_image_stream_t s;
    fw_image_stream_init(&s, slot);
    fw_image_status_t st = FW_IMAGE_OK;
    uint32_t n = 0, first = 0, skipped = 0;
    bool any = false;
    while (st == FW_IMAGE_OK && fread(blk, 1, sizeof blk, f) == sizeof blk) {
        bool use = false;
        uint32_t off = 0;
        st = fw_image_stream_block(&s, blk, &use, &off);
        if (st == FW_IMAGE_OK && use && !any) {
            first = n;
            any = true;
        }
        if (st == FW_IMAGE_OK && !use) skipped++;
        n++;
    }
    if (st == FW_IMAGE_OK && !fw_image_stream_done(&s)) st = FW_IMAGE_ERR_INCOMPLETE;
    printf("%s: %u blocks, %u skipped", argv[1], n, skipped);
    if (st != FW_IMAGE_OK) {
        printf("\nnot installable: %s (block %u)\n", fw_image_status_text(st), n ? n - 1 : 0);
        fclose(f);
        return 1;
    }
    printf(", an image of %u bytes from block %u\n", fw_image_stream_size(&s), first);
    fw_image_uf2_reader_t r = {file_read, f, first};
    fw_image_info_t info;
    st = fw_image_identify(fw_image_uf2_read, &r, fw_image_stream_size(&s), scratch, sizeof scratch, &info);
    fclose(f);
    if (st != FW_IMAGE_OK) {
        printf("not installable: %s\n", fw_image_status_text(st));
        return 1;
    }
    uint16_t major = 0, minor = 0;
    fw_image_version_encode(&info.v, &major, &minor);
    printf("installable: %s %s (IMAGE_DEF version %u.%u, try-before-you-buy)\n", FW_IMAGE_NAME, info.version, major,
           minor);
    return 0;
}
