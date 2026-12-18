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
 * The unit's settings in the Pico's flash (core/saved_config.h): the record lives in the flash's next-to-last 4 KB
 * sector, outside the partition table's slots (src/pico/partitions.json), so installing a new firmware leaves it as it
 * was; only an erase of the whole chip loses it. The last sector is left to the UF2 block for the RP2350 A2's erratum
 * E10, which a BOOTSEL drag onto an A2 writes there. 1.4.x kept the record in the last sector: while the
 * next-to-last is blank, it is read from there.
 *
 * Writing it erases the sector and programs it, which takes the flash away from both cores for tens of ms: it is
 * done through the SDK's flash_safe_execute, with core 1 (the display) parked in RAM and core 0's interrupts off,
 * and only between commands, with the 480Z's CTS dropped first (link_uart_hold_off) so that nothing it sends is lost
 * meanwhile. Core 0 only; core 1 must have called flash_safe_execute_core_init().
 */
#ifndef RMFE_PICO_FLASH_STORE_H
#define RMFE_PICO_FLASH_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The sector's bytes, to read in place (they are memory-mapped), and how many: saved_config_decode finds a record
 * in them or not. The last sector's while the next-to-last is blank (1.4.x's record). */
const uint8_t *flash_store_bytes(size_t *len);

/* Erases the sector and writes the record (len bytes, at most the sector's) at its start. False if it couldn't, or
 * what was written doesn't read back. */
bool flash_store_write(const uint8_t *rec, size_t len);

/* Erases the sector, and 1.4.x's if it holds anything: no record. False if it couldn't. */
bool flash_store_erase(void);

#endif
