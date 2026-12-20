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

/* The unit's settings in the Pico's flash: see flash_store.h. */
#include "pico/flash_store.h"

#include "pico/link_uart.h"

#include <stdio.h>
#include <string.h>

#include "hardware/flash.h"
#include "pico/flash.h"

/* From the flash's start: the next-to-last sector. The last is left to the absolute block that picotool puts first in
 * a UF2 for the RP2350 A2's erratum E10, which a BOOTSEL drag onto an A2 writes there, erasing that sector (RP2350
 * datasheet, appendix D.2.1). 1.4.x kept the settings in the last: they are read from there while this one is blank. */
#define SECTOR_OFFSET     (PICO_FLASH_SIZE_BYTES - 2u * FLASH_SECTOR_SIZE)
#define OLD_SECTOR_OFFSET (PICO_FLASH_SIZE_BYTES - FLASH_SECTOR_SIZE)
#define LOCKOUT_MS        100u /* for core 1 to park, and to come back */

extern char __flash_binary_end; /* the SDK's linker script: the end of the firmware in flash */

static uint8_t page_buf[FLASH_SECTOR_SIZE]; /* not on the 4 KB stack */
static size_t program_len;                  /* page_buf's bytes to program, whole pages */
static uint32_t write_offset;               /* the sector do_write erases (and programs) */

/* Read through the untranslated window: running from a slot of the partition table (pico/fw_update.h), only the
 * slot is mapped at XIP_BASE, and reading past it faults (RP2350 datasheet 5.1.19). Uncached too, so a write is seen
 * at once. */
static const uint8_t *at(uint32_t offset) {
    return (const uint8_t *)(XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE + offset);
}

static const uint8_t *sector(void) {
    return at(SECTOR_OFFSET);
}

static bool erased(const uint8_t *p) {
    for (size_t i = 0; i < FLASH_SECTOR_SIZE; i++)
        if (p[i] != 0xFF) return false;
    return true;
}

/* Whether the firmware ends before the sector: if it doesn't, writing the sector would overwrite it. This catches
 * only a firmware too big when it runs from the flash's start (no partition table): __flash_binary_end is a linked
 * address, and from a slot of the partition table that is the slot's, not the flash's. There, what keeps the
 * settings safe is the table itself: src/pico/partitions.json's two 1536 KB slots end about 1 MB short of the settings'
 * sector. */
static bool sector_free(void) {
    if ((uintptr_t)&__flash_binary_end <= XIP_BASE + SECTOR_OFFSET) return true;
    printf("FLASH: the firmware reaches the settings' sector: not written\n");
    return false;
}

/* Run by flash_safe_execute, with interrupts off and core 1 parked. */
static void do_write(void *param) {
    (void)param;
    flash_range_erase(write_offset, FLASH_SECTOR_SIZE);
    if (program_len) flash_range_program(write_offset, page_buf, program_len);
}

static bool run(void) {
    link_uart_hold_off();
    int rc = flash_safe_execute(do_write, NULL, LOCKOUT_MS);
    if (rc != PICO_OK) {
        printf("FLASH: couldn't write the settings' sector (%d)\n", rc);
        return false;
    }
    return true;
}

const uint8_t *flash_store_bytes(size_t *len) {
    *len = FLASH_SECTOR_SIZE;
    return erased(sector()) ? at(OLD_SECTOR_OFFSET) : sector();
}

bool flash_store_write(const uint8_t *rec, size_t len) {
    if (len > sizeof page_buf || !sector_free()) return false;
    memset(page_buf, 0xFF, sizeof page_buf); /* the rest of the last page as erased */
    memcpy(page_buf, rec, len);
    program_len = (len + FLASH_PAGE_SIZE - 1u) / FLASH_PAGE_SIZE * FLASH_PAGE_SIZE;
    write_offset = SECTOR_OFFSET;
    if (!run()) return false;
    if (memcmp(sector(), rec, len) != 0) { /* the SDK flushes the XIP cache after programming */
        printf("FLASH: the settings didn't read back as written\n");
        return false;
    }
    return true;
}

bool flash_store_erase(void) {
    if (!sector_free()) return false;
    program_len = 0;
    write_offset = SECTOR_OFFSET;
    if (!run()) return false;
    if (erased(at(OLD_SECTOR_OFFSET))) return true;
    write_offset = OLD_SECTOR_OFFSET; /* or 1.4.x's settings would be read again */
    return run();
}
