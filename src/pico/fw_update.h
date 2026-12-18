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
 * Updating the firmware from the SD card (docs/firmware.md, "From the SD card"), with the RP2350 boot ROM's A/B
 * slots (RP2350 datasheet 5.1.7, 5.1.16-5.1.18): the flash has a partition table (src/pico/partitions.json) with
 * two slots for the firmware. The update, a release's UF2 (core/fw_image.h), is checked whole, then written into
 * the slot that isn't running, its first sector last (so a slot written halfway has no image to boot), each sector
 * read back. Then the unit restarts with a flash update boot into it. The firmware is marked try-before-you-buy: once
 * started it must confirm itself (fw_update_buy) within 16.7 s, or the boot ROM restarts the old one.
 *
 * Without the partition table (a unit installed before 1.5.0, or flashed by the debugger as before) the firmware
 * runs as before, and an update from the card is refused until the table is installed once (docs/firmware.md).
 *
 * Core 0 only; writing the flash parks core 1 (flash_safe_execute), which must have called
 * flash_safe_execute_core_init(). Each step is between the 480Z's commands, with its CTS dropped while the flash is
 * written, as pico/flash_store.c does.
 */
#ifndef RMFE_PICO_FW_UPDATE_H
#define RMFE_PICO_FW_UPDATE_H

#include <stdbool.h>

#include "core/config.h"
#include "core/fw_image.h"
#include "pico/sd_store.h"

/* At start-up: which slot is running, if any. Prints it. */
void fw_update_init(void);

/* After start-up, once core 1 is started (it waits up to a second for it to be ready to park): confirms a newly
 * installed firmware (explicit_buy) if the boot ROM waits for that, so it stays; then finds the slot for an update.
 * Within 16.7 s of starting, or the boot ROM goes back to the old firmware. */
void fw_update_buy(void);

/* The unit has the two slots, so an update can be installed. */
bool fw_update_slots(void);

/* The firmware in the UF2 at path, if it is one the unit would install (core/fw_image.h): its version into *info.
 * A quick look (its first blocks), for listing it; fw_update_begin checks the whole file. */
bool fw_update_identify(const char *path, fw_image_info_t *info);

/* Looks for updates on the card: files named as releases are (fw_image_is_update_name) in its root and in RMFE/,
 * and keeps the newest the unit would install. At start-up and whenever the card comes back. */
void fw_update_scan(void);

/* The card has gone: no update now. */
void fw_update_forget(void);

/* The update found by the last scan: true, its version and path (FAT, from the root). */
bool fw_update_found(fw_image_info_t *info, const char **path);

/* Installs the firmware in the UF2 at path into the other slot: begin, then step until done, then
 * fw_update_restart(). Each step reads 8 KB of the file, and in the second half writes a 4 KB sector of the flash.
 * On failure *why says why in a few words; the running firmware is untouched either way. */
bool fw_update_begin(const char *path, const char **why);
sd_step_t fw_update_step(const char **why);

/* Restarts into the firmware just written, with a flash update boot. Doesn't return. Write back what the drives
 * have cached first. */
_Noreturn void fw_update_restart(void);

#endif
