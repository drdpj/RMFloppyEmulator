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

/* Writes the blank disc the menu makes (core/disk_blank.h) to a file, for tests/check_blank.py to compare with
 * tools/imd/make_blank.py's. usage: blank_write sd|dd|qd OUT.IMD */
#include "core/disk_blank.h"
#include "core/rmfe_assert.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Noreturn void rmfe_assert_fail(const char *file, int line, const char *expr) {
    fprintf(stderr, "blank_write: assertion failed: %s (%s:%d)\n", expr, file, line);
    abort();
}

int main(int argc, char **argv) {
    static const char *const names[DISK_BLANK_FORMATS] = {"sd", "dd", "qd"};
    if (argc != 3) {
        fprintf(stderr, "usage: blank_write sd|dd|qd OUT.IMD\n");
        return 2;
    }
    unsigned k = 0;
    while (k < DISK_BLANK_FORMATS && strcmp(argv[1], names[k]) != 0)
        k++;
    if (k == DISK_BLANK_FORMATS) {
        fprintf(stderr, "blank_write: no format %s\n", argv[1]);
        return 2;
    }
    disk_blank_format_t f = (disk_blank_format_t)k;
    FILE *out = fopen(argv[2], "wb");
    if (!out) {
        perror(argv[2]);
        return 1;
    }
    uint8_t buf[DISK_BLANK_CYLINDER_MAX];
    size_t len = 0;
    bool ok = disk_blank_header(buf, sizeof buf, &len) == DISK_OK && fwrite(buf, 1, len, out) == len;
    for (unsigned c = 0; ok && c < disk_blank_cylinders(f); c++)
        ok = disk_blank_cylinder(f, c, buf, sizeof buf, &len) == DISK_OK && fwrite(buf, 1, len, out) == len;
    ok = fclose(out) == 0 && ok;
    if (!ok) fprintf(stderr, "blank_write: writing %s failed\n", argv[2]);
    return ok ? 0 : 1;
}
