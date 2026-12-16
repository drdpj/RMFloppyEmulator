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

#define SECTOR_OFFSET (PICO_FLASH_SIZE_BYTES - FLASH_SECTOR_SIZE) /* from the flash's start */
#define LOCKOUT_MS    100u                                        /* for core 1 to park, and to come back */

extern char __flash_binary_end; /* the SDK's linker script: the end of the firmware in flash */

static uint8_t page_buf[FLASH_SECTOR_SIZE]; /* not on the 4 KB stack */
static size_t program_len;                  /* page_buf's bytes to program, whole pages */

static const uint8_t *sector(void) {
    return (const uint8_t *)(XIP_BASE + SECTOR_OFFSET);
}

/* Whether the firmware ends before the sector: if it doesn't, writing the sector would overwrite it. */
static bool sector_free(void) {
    if ((uintptr_t)&__flash_binary_end <= XIP_BASE + SECTOR_OFFSET) return true;
    printf("FLASH: the firmware reaches the settings' sector: not written\n");
    return false;
}

/* Run by flash_safe_execute, with interrupts off and core 1 parked. */
static void do_write(void *param) {
    (void)param;
    flash_range_erase(SECTOR_OFFSET, FLASH_SECTOR_SIZE);
    if (program_len) flash_range_program(SECTOR_OFFSET, page_buf, program_len);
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
    return sector();
}

bool flash_store_write(const uint8_t *rec, size_t len) {
    if (len > sizeof page_buf || !sector_free()) return false;
    memset(page_buf, 0xFF, sizeof page_buf); /* the rest of the last page as erased */
    memcpy(page_buf, rec, len);
    program_len = (len + FLASH_PAGE_SIZE - 1u) / FLASH_PAGE_SIZE * FLASH_PAGE_SIZE;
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
    return run();
}
